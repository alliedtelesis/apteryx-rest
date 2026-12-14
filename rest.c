/**
 * @file rest.c
 *
 * Copyright 2018, Allied Telesis Labs New Zealand, Ltd
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#include "internal.h"
/* From libapteryx */
extern bool add_callback (const char *type, const char *path, void *fn, bool value,
                          void *data, uint32_t flags, guint timeout_ms);
extern bool delete_callback (const char *type, const char *path, void *fn, void *data);
#include <jansson.h>

#define HTTP_CODE_OK                    200
#define HTTP_CODE_CREATED               201
#define HTTP_CODE_NO_CONTENT            204
#define HTTP_CODE_NOT_MODIFIED          304
#define HTTP_CODE_BAD_REQUEST           400
#define HTTP_CODE_FORBIDDEN             403
#define HTTP_CODE_NOT_FOUND             404
#define HTTP_CODE_NOT_SUPPORTED         405
#define HTTP_CODE_CONFLICT              409
#define HTTP_CODE_PRECONDITION_FAILED   412
#define HTTP_CODE_INTERNAL_SERVER_ERROR 500

typedef enum
{
    REST_E_TAG_NONE,
    REST_E_TAG_IN_USE,
    REST_E_TAG_INVALID_VALUE,
    REST_E_TAG_REQ_TOO_BIG,
    REST_E_TAG_RESP_TOO_BIG,
    REST_E_TAG_MISING_ATTRIB,
    REST_E_TAG_BAD_ATTRIB,
    REST_E_TAG_UNKNOWN_ATTRIB,
    REST_E_TAG_BAD_ELEMENT,
    REST_E_TAG_UNKNOWN_ELEMENT,
    REST_E_TAG_UNKNOWN_NS,
    REST_E_TAG_ACCESS_DENIED,
    REST_E_TAG_LOCK_DENIED,
    REST_E_TAG_RESOURCE_DENIED,
    REST_E_TAG_ROLLBACK_FAILED,
    REST_E_TAG_DATA_EXISTS,
    REST_E_TAG_DATA_MISSING,
    REST_E_TAG_OPER_NOT_SUPPORTED,
    REST_E_TAG_OPER_FAILED,
    REST_E_TAG_PARTIAL_OPER,
    REST_E_TAG_MALFORMED,
    REST_E_TAG_MAX,
} rest_e_tag;

typedef struct _log_params
{
    const char *remote_user;
    const char *remote_addr;
    char *key;
    int rc;
} log_params;

const char *error_tags[REST_E_TAG_MAX] = {
    "",
    "in-use",
    "invalid-value",
    "(request) too-big",
    "(response) too-big",
    "missing-attribute",
    "bad-attribute",
    "unknown-attribute",
    "bad-element",
    "unknown-element",
    "unknown-namespace",
    "access-denied",
    "lock-denied",
    "resource-denied",
    "rollback-failed",
    "data-exists",
    "data-missing",
    "operation-not-supported",
    "operation-failed",
    "partial-operation",
    "malformed-message"
};

/* The data models. A request holds the ones current when it started for as
 * long as it runs, so that a reload (when the YANG library changes) can
 * replace them without pulling them out from under it. */
static sch_instance *g_current = NULL;
static GMutex g_schema_lock;
static __thread sch_instance *t_schema = NULL;
#define g_schema (t_schema ? t_schema : g_current)
static char *g_models_path = NULL;
/* Every model is loaded, and not those the YANG library lists */
static bool g_all_models = false;
/* The content-id of the YANG library the models were loaded from */
static char *g_content_id = NULL;
static GMutex g_reload_lock;
static time_t g_boottime = 0;

/* The current data models, with a reference that sch_free drops */
static sch_instance *
schema_hold (void)
{
    sch_instance *schema;

    g_mutex_lock (&g_schema_lock);
    schema = sch_ref (g_current);
    g_mutex_unlock (&g_schema_lock);
    return schema;
}

static char *
restconf_error (int status, rest_e_tag error_tag)
{
    json_t *json = json_object();
    json_t *errors = json_object();
    json_t *array = json_array ();
    json_t *error = json_object();
    char *output;

    if (status == HTTP_CODE_FORBIDDEN)
    {
        json_object_set_new (error, "error-type", json_string ("protocol"));
    }
    else if (status == HTTP_CODE_NOT_FOUND)
    {
        json_object_set_new (error, "error-type", json_string ("application"));
        json_object_set_new (error, "error-message", json_string ("uri path not found"));
    }
    else if (status == HTTP_CODE_NOT_SUPPORTED)
    {
        json_object_set_new (error, "error-type", json_string ("application"));
        json_object_set_new (error, "error-message", json_string ("requested operation is not supported"));
    }
    else if (status == HTTP_CODE_CONFLICT)
    {
        json_object_set_new (error, "error-type", json_string ("application"));
        json_object_set_new (error, "error-message", json_string ("object already exists"));
    }
    else if (status == HTTP_CODE_PRECONDITION_FAILED)
    {
        json_object_set_new (error, "error-type", json_string ("application"));
        json_object_set_new (error, "error-message", json_string ("object modified"));
    }
    else
    {
        json_object_set_new (error, "error-type", json_string ("application"));
        if (error_tag == REST_E_TAG_INVALID_VALUE)
            json_object_set_new (error, "error-message", json_string ("Invalid input parameter"));
        else
            json_object_set_new (error, "error-message", json_string ("malformed request syntax"));
    }
    if (error_tag != REST_E_TAG_NONE)
    {
        json_object_set_new (error, "error-tag", json_string (error_tags[error_tag]));
    }
    json_array_append_new (array, error);
    json_object_set_new (errors, "error", array);
    json_object_set_new (json, "ietf-restconf:errors", errors);

    output = json_dumps (json, 0);
    json_decref (json);
    return output;
}

static void
log_get_head (int flags, const char *path, const char *remote_user,
              const char *remote_addr, int rc)
{
    if ((flags & FLAGS_METHOD_GET) && (logging & LOG_GET))
    {
        NOTICE ("GET   [%3d] %s@%s %s\n", rc, remote_user, remote_addr, path);
    }
    else if ((flags & FLAGS_METHOD_HEAD) && (logging & LOG_HEAD))
    {
        NOTICE ("HEAD  [%3d] %s@%s %s\n", rc, remote_user, remote_addr, path);
    }
}

static void
log_long_value (char *ptr, int len)
{
    bool chunk = false;
    char temp;
    GString *chunk_str;

    while (len)
    {
        if (len < LOG_CHUNK + LOG_FLEX)
            chunk = false;
        else
        {
            temp = ptr[LOG_CHUNK];
            ptr[LOG_CHUNK] = '\0';
            chunk = true;
        }
        chunk_str = g_string_new (ptr);
        g_string_replace (chunk_str, "\n", "\\n", 0);
        NOTICE ("%s\n", chunk_str->str);
        g_string_free (chunk_str, TRUE);
        if (chunk)
        {
            ptr[LOG_CHUNK] = temp;
            ptr += LOG_CHUNK;
            len -= LOG_CHUNK;
        }
        else
            break;
    }
}

static gboolean
log_modified_leafs (GNode *node, gpointer arg)
{
    log_params *params = (log_params *) arg;
    char *path = NULL;
    char *value = NULL;
    char *ptr;
    char temp;
    int len = 0;
    bool chunk = false;
    GString *value_str;

    path = apteryx_node_path (node);
    value = strrchr (path, '/');
    if (value)
    {
        *value = '\0';
        value++;
    }
    if (!value || strlen (value) == 0)
    {
        value = "";
    }
    len = strlen (value);
    /* LOG_FLEX is used to stop a remaining log message having only a few characters */
    if (len > LOG_CHUNK + LOG_FLEX)
    {
        temp = value[LOG_CHUNK];
        value[LOG_CHUNK] = '\0';
        chunk = true;
    }

    value_str = g_string_new (value);
    g_string_replace (value_str, "\n", "\\n", 0);
    NOTICE ("%s[%3d] %s@%s %s=%s\n",
            params->key, params->rc, params->remote_user, params->remote_addr, path, value_str->str);
    g_string_free (value_str, TRUE);

    if (chunk)
    {
        /* The value is a long string, break it up into chunks */
        value[LOG_CHUNK] = temp;
        ptr = &value[LOG_CHUNK];
        len -= LOG_CHUNK;
        log_long_value (ptr, len);
    }
    g_free (path);
    return FALSE;
}

static gboolean
log_deleted_leafs (GNode *node, gpointer arg)
{
    log_params *params = (log_params *) arg;
    char *path = NULL;

    if (!node->data || strlen (node->data) == 0)
        node = node->parent;

    if (node)
    {
        path = apteryx_node_path (node);
        if (node->data)
            NOTICE ("%s[%3d] %s@%s %s\n",
                    params->key, params->rc, params->remote_user, params->remote_addr, path);
    }
    g_free (path);
    return FALSE;
}

static void
log_post_put_patch (int flags, const char *path, GNode *root, const char *remote_user,
                    const char *remote_addr, int rc)
{
    char *key = NULL;

    if ((flags & FLAGS_METHOD_POST) && (logging & LOG_POST))
        key = "POST  ";
    else if ((flags & FLAGS_METHOD_PUT) && (logging & LOG_PUT))
        key = "PUT   ";
    else if ((flags & FLAGS_METHOD_PATCH) && (logging & LOG_PATCH))
        key = "PATCH ";

    if (key)
    {
        log_params params;
        params.remote_user = remote_user;
        params.remote_addr = remote_addr;
        params.key = key;
        params.rc = rc;
        if (root)
            g_node_traverse (root, G_IN_ORDER, G_TRAVERSE_LEAVES, -1, log_modified_leafs,
                             (gpointer) &params);
        else
            NOTICE ("%s[%3d] %s@%s %s\n",
                    key, rc, remote_user, remote_addr, path);
    }
}

static void
log_delete (int flags, const char *path, GNode *tree, const char *remote_user,
            const char *remote_addr, int rc)
{
    char *key = NULL;

    if ((flags & FLAGS_METHOD_DELETE) && (logging & LOG_DELETE))
    {
        log_params params;
        key = "DELETE";

        params.remote_user = remote_user;
        params.remote_addr = remote_addr;
        params.key = key;
        params.rc = rc;

        if (tree)
            g_node_traverse (tree, G_IN_ORDER, G_TRAVERSE_LEAVES, -1, log_deleted_leafs,
                             (gpointer) &params);
        else
            NOTICE ("%s[%3d] %s@%s %s\n",
                    key, rc, remote_user, remote_addr, path);
    }
}

static void
rest_api_xml (req_handle handle)
{
    char *xmlbuf = sch_dump_xml (g_schema);
    char *resp = g_strdup_printf ("Status: 200\r\n"
                                  "Content-Type: text/xml\r\n"
                                  "Content-Length: %zu\r\n\r\n",
                                  strlen (xmlbuf));
    VERBOSE ("RESP:\n%s\n", resp);
    send_response (handle, resp, false);
    free (resp);
    send_response (handle, xmlbuf, true);
    free (xmlbuf);
    return;
}

extern char api_html[];
static void
rest_api_html (req_handle handle)
{
    char *resp = g_strdup_printf ("Status: 200\r\n"
                                  "Content-Type: text/html\r\n"
                                  "Content-Length: %zu\r\n\r\n",
                                  strlen (api_html));
    VERBOSE ("RESP:\n%s\n", resp);
    send_response (handle, resp, false);
    free (resp);
    send_response (handle, api_html, true);
    return;
}

/* RFC 8040 7 */
static rest_e_tag
rest_rpc_error_tag (int status)
{
    switch (status)
    {
    case HTTP_CODE_BAD_REQUEST:
    case HTTP_CODE_NOT_FOUND:
        return REST_E_TAG_INVALID_VALUE;
    case 401:
    case HTTP_CODE_FORBIDDEN:
        return REST_E_TAG_ACCESS_DENIED;
    case HTTP_CODE_CONFLICT:
        return REST_E_TAG_DATA_EXISTS;
    case HTTP_CODE_NOT_SUPPORTED:
        return REST_E_TAG_OPER_NOT_SUPPORTED;
    default:
        return status < 500 ? REST_E_TAG_INVALID_VALUE : REST_E_TAG_OPER_FAILED;
    }
}

sch_node *
rest_rpc_schema (sch_node *schema)
{
    sch_node *_schema;

    /* Executable nodes are RPC's */
    if (sch_is_executable (schema))
        return schema;
    /* Special case to support a container that also has an RPC with the same name */
    if (sch_is_list (schema))
        _schema = sch_node_child (sch_node_child_first (schema), "_");
    else
        _schema = sch_node_child (schema, "_");
    if (_schema && sch_is_executable (_schema))
        return _schema;
    /* Not an RPC */
    return NULL;
}

/* An absent output field: an empty list, or null */
static json_t *
rest_rpc_absent_field (int flags, sch_node *oschema, const char *field)
{
    sch_node *fschema = sch_node_child (oschema, field);
    if (fschema && (sch_is_list (fschema) || sch_is_leaf_list (fschema)))
        return (flags & FLAGS_JSON_FORMAT_ARRAYS) ? json_array () : json_object ();
    return json_null ();
}

/* An RPC's response. With field, a successful one always has a body: the output ("*"), or
   just that output field's value */
static char *
rest_rpc (int flags, GNode *node, sch_node *schema, json_t *json, const char *field)
{
    char *path;
    int schflags = 0;
    GNode *input = NULL;
    GNode *output = NULL;
    rest_e_tag error_tag = REST_E_TAG_NONE;
    char *error_string = NULL;
    char *data = NULL;
    char *resp;
    rest_rpc_error error;
    int rc;
    int status = 0;

    /* get_response_node() walks down a fixed number of levels and returns
       NULL if the tree is shallower than that, so the node we are asked to
       execute may not exist. */
    if (!node)
        return NULL;

    path = apteryx_node_path (node);

    /* Special case: We consider /operations to be a root node and hence
       support non-native namespaces at this node. This allows us to have
       multiple data models with the same root rpc. */
    if (g_ascii_strncasecmp (path, "/operations", strlen("/operations")) == 0)
    {
        sch_ns *ns = sch_node_ns (schema);
        if (ns && !sch_ns_native (g_schema, ns))
        {
            const char *prefix = sch_ns_prefix (g_schema, ns);
            const char *name = APTERYX_NAME (node);
            char *_path = g_strdup_printf ("/operations/%s:%s", prefix, name);
            free (path);
            path = _path;
        }
    }

    /* Set formating flags for input/output */
    if (verbose)
        schflags |= SCH_F_DEBUG;
    if (flags & FLAGS_JSON_FORMAT_ARRAYS)
        schflags |= SCH_F_JSON_ARRAYS;
    if (flags & FLAGS_JSON_FORMAT_TYPES)
        schflags |= SCH_F_JSON_TYPES;
    if (flags & FLAGS_JSON_FORMAT_NS)
        schflags |= (SCH_F_NS_MODEL_NAME|SCH_F_NS_PREFIX);
    if (flags & FLAGS_CONDITIONS)
        schflags |= SCH_F_CONDITIONS;

    if (json)
    {
        /* RESTCONF mandates "input" (or nothing) be the primary data object
        for rpc requests. In non-restconf mode we are more relaxed but to match
        the data model we need to provide that top level "input" node */
        if (!(flags & FLAGS_RESTCONF) && json_object_size (json))
        {
            const char *key = NULL;
            if (json_object_size (json) == 1)
            {
                key = json_object_iter_key (json_object_iter(json));
                const char *colon = key ? strchr (key, ':') : NULL;
                if (colon) key = colon + 1;
                if (g_strcmp0 (key, "input") != 0)
                    key = NULL;
            }
            if (key == NULL)
            {
                json_t *obj = json_object ();
                json_object_set_new (obj, "input", json);
                json = obj;
            }
        }

        /* Parse the input - always set types */
        input = sch_json_to_gnode (g_schema, schema, json, schflags | SCH_F_JSON_TYPES);
        json_decref (json);

        /* Check parsing succeeded and we have input when required */
        if (!input)
        {
            switch (sch_last_err ())
            {
            case SCH_E_NOSCHEMANODE:
                rc = HTTP_CODE_NOT_FOUND;
                error_tag = REST_E_TAG_INVALID_VALUE;
                break;
            case SCH_E_NOTREADABLE:
            case SCH_E_NOTWRITABLE:
                rc = HTTP_CODE_FORBIDDEN;
                error_tag = REST_E_TAG_ACCESS_DENIED;
                break;
            default:
                rc = HTTP_CODE_BAD_REQUEST;
                error_tag = REST_E_TAG_INVALID_VALUE;
                break;
            }
            goto exit;
        }
    }

    error = rest_rpc_execute (flags, path, input, &output, &error_string, &status);
    switch (error)
    {
        case REST_RPC_E_NONE:
            if (output)
                rc = HTTP_CODE_OK;
            else
                rc = HTTP_CODE_NO_CONTENT;
            break;
        case REST_RPC_E_FAIL:
            rc = status ? status : HTTP_CODE_BAD_REQUEST;
            error_tag = status ? rest_rpc_error_tag (status) : REST_E_TAG_OPER_FAILED;
            break;
        case REST_RPC_E_NOT_FOUND:
            rc = HTTP_CODE_NOT_SUPPORTED;
            error_tag = REST_E_TAG_OPER_NOT_SUPPORTED;
            break;
        case REST_RPC_E_INTERNAL:
            rc = HTTP_CODE_INTERNAL_SERVER_ERROR;
            error_tag = REST_E_TAG_OPER_FAILED;
            break;
        default:
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_INVALID_VALUE;
            break;
    }

    if (output)
    {
        /* Get schema output node */
        schema = sch_node_child (schema, "output");
        if (schema)
        {
            /* Convert the data to json from the expected path offset */
            json_t *json = sch_gnode_to_json (g_schema, schema, output, schflags);
            if (!json && field && rc < 400)
            {
                /* Nothing to send (an empty list): no output */
                json = json_object ();
                json_object_set_new (json, "output", json_object ());
            }
            if (json && (flags & FLAGS_RESTCONF) && rc >= 400)
            {
                /* The handler's output is the error-info */
                json_t *info = json_object_iter_value (json_object_iter (json));
                json_t *error = json_object ();
                json_t *array = json_array ();
                json_t *errors = json_object ();
                json_object_set_new (error, "error-type", json_string ("application"));
                json_object_set_new (error, "error-tag", json_string (error_tags[error_tag]));
                if (error_string)
                    json_object_set_new (error, "error-message", json_string (error_string));
                if (json_is_object (info) && json_object_size (info))
                    json_object_set (error, "error-info", info);
                json_array_append_new (array, error);
                json_object_set_new (errors, "error", array);
                json_decref (json);
                json = json_object ();
                json_object_set_new (json, "ietf-restconf:errors", errors);
            }
            else if (json && !(flags & FLAGS_RESTCONF))
            {
                /* Chop off the output node */
                json_t *json_new = json_object_iter_value (json_object_iter (json));
                json_incref (json_new);
                json_decref (json);
                json = json_new;
                if (field && strcmp (field, "*") != 0 && rc < 400)
                {
                    json_new = json_object_get (json, field);
                    if (json_new)
                        json_incref (json_new);
                    else
                        json_new = rest_rpc_absent_field (flags, schema, field);
                    json_decref (json);
                    json = json_new;
                }
                /* If there is only one value in the output and we have been asked to
                strip root elements then remove the key and return the value only */
                else if (!field && !(flags & FLAGS_JSON_FORMAT_ROOT) && json_object_size (json) == 1)
                {
                    /* Chop off the root node */
                    json_t *json_new = json_object_iter_value (json_object_iter (json));
                    json_incref (json_new);
                    json_decref (json);
                    json = json_new;
                }
            }
            if (!json || (data = json_dumps (json, JSON_ENCODE_ANY)) == NULL)
            {
                ERROR ("REST: Failed to convert rpc output to json\n");
                rc = HTTP_CODE_INTERNAL_SERVER_ERROR;
            }
            apteryx_free_tree (output);
            if (json)
                json_decref (json);
        }
        else
        {
            ERROR ("REST: no output node in schema\n");
            rc = HTTP_CODE_INTERNAL_SERVER_ERROR;
        }
    }
    else if (field && rc == HTTP_CODE_NO_CONTENT && !(flags & FLAGS_RESTCONF) && sch_node_child (schema, "output"))
    {
        /* No output: an empty one */
        json_t *json = strcmp (field, "*") == 0 ? json_object () :
            rest_rpc_absent_field (flags, sch_node_child (schema, "output"), field);
        data = json_dumps (json, JSON_ENCODE_ANY);
        json_decref (json);
        rc = HTTP_CODE_OK;
    }

exit:
    if (!data && rc >= 400 && rc < 600)
    {
        if (flags & FLAGS_RESTCONF)
        {
            json_t *json = json_object();
            json_t *errors = json_object();
            json_t *array = json_array ();
            json_t *error = json_object();
            json_object_set_new (error, "error-type", json_string ("application"));
            if (error_tag != REST_E_TAG_NONE)
                json_object_set_new (error, "error-tag", json_string (error_tags[error_tag]));
            if (error_string)
                json_object_set_new (error, "error-message", json_string (error_string));
            json_array_append_new (array, error);
            json_object_set_new (errors, "error", array);
            json_object_set_new (json, "ietf-restconf:errors", errors);
            data = json_dumps (json, 0);
            json_decref (json);
        }
        else if (error_string)
        {
            json_t *json = json_object();
            json_object_set_new (json, "message", json_string (error_string));
            data = json_dumps (json, 0);
            json_decref (json);
        }
    }

    resp = g_strdup_printf ("Status: %d\r\n"
                            "Content-Type: %s\r\n"
                            "Content-Length: %zu\r\n"
                            "\r\n" "%s", rc,
                            flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json",
                            data ? strlen (data) : 0,
                            data ? : "");
    free (data);
    free (error_string);
    apteryx_free_tree (input);
    free (path);
    return resp;
}

static int
apteryx_json_search (const char *path, char **data)
{
    sch_node *root, *node;
    char *_path;
    int len;
    GList *children, *iter;
    bool first = true;
    char *buffer;

    /* Create a version of the path without the trailing '/' */
    _path = strdup (path);
    if (!_path)
        return HTTP_CODE_INTERNAL_SERVER_ERROR;
    len = strlen (path);
    _path[len - 1] = '\0';

    /* Validate starting path */
    if ((root = sch_lookup (g_schema, _path)) == NULL)
    {
        free (_path);
        return HTTP_CODE_NOT_FOUND;
    }
    if (!sch_is_readable (root))
    {
        free (_path);
        return HTTP_CODE_FORBIDDEN;
    }

    /* Do the Apteryx search */
    *data = g_strdup_printf ("{\"%s\": [", len > 2 ? strrchr (_path, '/') + 1 : "");
    children = apteryx_search (path);
    children = g_list_sort (children, (GCompareFunc) strcasecmp);
    for (iter = children; iter; iter = g_list_next (iter))
    {
        path = strrchr ((const char *) iter->data, '/') + 1;
        if ((node = sch_node_child (root, path)) != NULL && sch_is_readable (node))
        {
            buffer = *data;
            *data = g_strdup_printf ("%s%s\"%s\"", buffer, first ? "" : ",", path);
            free (buffer);
            first = false;
        }
    }
    buffer = *data;
    *data = g_strdup_printf ("%s]}", buffer);
    free (buffer);

    g_list_free_full (children, free);
    free (_path);
    return HTTP_CODE_OK;
}

static char *
rest_api_search (int flags, const char *path, const char *if_none_match, const char *if_modified_since,
                 const char *remote_user, const char *remote_addr)
{
    char *_path;
    char *data = NULL;
    uint64_t ts = 0;
    char *resp;
    int rc;

    (void) flags;
    (void) if_modified_since;
    _path = strdup (path);
    _path[strlen (path) - 1] = '\0';
    ts = apteryx_timestamp (_path);
    g_free (_path);
    if (if_none_match && if_none_match[0] != '\0' &&
        ts == strtoull (if_none_match, NULL, 16))
    {
        rc = HTTP_CODE_NOT_MODIFIED;
        goto exit;
    }

    rc = apteryx_json_search (path, &data);

  exit:
    if (logging)
        log_get_head (FLAGS_METHOD_GET, path, remote_user, remote_addr, rc);

    resp = g_strdup_printf ("Status: %d\r\n"
                            "Etag: %" PRIX64 "\r\n"
                            "Content-Type: application/json\r\n"
                            "Content-Length: %zu\r\n"
                            "\r\n" "%s", rc, ts,
                            data ? strlen (data) : 0,
                            data ? : "");
    free (data);
    return resp;
}

static GNode*
get_response_node (GNode *tree, int rdepth)
{
    GNode *rnode = tree;
    while (--rdepth && rnode)
        rnode = rnode->children;
    return rnode;
}

static char *
rest_api_get (int flags, const char *path, const char *if_none_match, const char *if_modified_since,
              const char *remote_user, const char *remote_addr)
{
    const char *qmark;
    char *rpath = NULL;
    sch_node *qschema = NULL;
    char *apath = NULL;
    json_t *json = NULL;
    uint64_t ts = 0;
    int rc = HTTP_CODE_OK;
    rest_e_tag error_tag = REST_E_TAG_NONE;
    GNode *query, *tree;
    char *json_string = NULL;
    char *resp = NULL;
    int schflags = 0;
    int qdepth, rdepth;
    int param_depth = 0;
    int diff;

    /* If a request is made to /restconf/data (in which case the path is now empty) it is analogous to a
       request to /restconf/data/ietf-yang-library:yang-library */
    if (!strlen (path) && (flags & FLAGS_RESTCONF))
        path = "/ietf-yang-library:yang-library";

    /* Separate the path from any query string */
    qmark = strchr (path, '?');
    if (qmark)
    {
        path = (const char *) (rpath = strndup (path, rpath - path));
        if (!path)
        {
            rc = HTTP_CODE_INTERNAL_SERVER_ERROR;
            goto exit;
        }
        qmark += 1;
    }

    /* Parsing options */
    if (verbose)
        schflags |= SCH_F_DEBUG;
    if (flags & FLAGS_JSON_FORMAT_ARRAYS)
        schflags |= SCH_F_JSON_ARRAYS;
    if (flags & FLAGS_JSON_FORMAT_TYPES)
        schflags |= SCH_F_JSON_TYPES;
    if (flags & FLAGS_CONDITIONS)
        schflags |= SCH_F_CONDITIONS;
    if (flags & FLAGS_IDREF_VALUES)
        schflags |= SCH_F_IDREF_VALUES;
    if (flags & FLAGS_JSON_FORMAT_NS)
    {
        schflags |= SCH_F_NS_MODEL_NAME;
        if (flags & FLAGS_FORCE_NS_PREFIX)
        {
            schflags |= SCH_F_NS_PREFIX;
        }
        else
        {
            /* If the prefix/model name is not specified in the request
               then dont include it in the reply */
            const char *colon = strchr (path, ':');
            const char *slash = strchr (path, '/');
            if (slash)
                slash = strchr (slash + 1, '/');
            if (colon && (!slash || colon < slash))
                schflags |= SCH_F_NS_PREFIX;
        }
    }

    /* Convert the path to a GNode tree to use as the base of the apteryx query */
    query = sch_path_to_gnode (g_schema, NULL, path, schflags, &qschema);
    if (!query || !qschema)
    {
        VERBOSE ("REST: Path \"%s\" invalid\n", path);
        switch (sch_last_err ())
        {
        case SCH_E_NOTREADABLE:
        case SCH_E_NOTWRITABLE:
            rc = HTTP_CODE_FORBIDDEN;
            error_tag = REST_E_TAG_ACCESS_DENIED;
            break;
        case SCH_E_NOSCHEMANODE:
        default:
            rc = HTTP_CODE_NOT_FOUND;
            error_tag = REST_E_TAG_INVALID_VALUE;
        }
        goto exit;
    }
    if (sch_is_leaf (qschema) && !sch_is_readable (qschema))
    {
        VERBOSE ("REST: Path \"%s\" not readable\n", path);
        rc = HTTP_CODE_FORBIDDEN;
        error_tag = REST_E_TAG_ACCESS_DENIED;
        goto exit;
    }

    /* Get the depth of the response which is the depth of the query
       OR the up until the first path wildcard */
    qdepth = g_node_max_height (query);
    rdepth = 1;
    GNode *rnode = query;
    while (rnode &&
           g_node_n_children (rnode) == 1 &&
           g_strcmp0 (APTERYX_NAME (g_node_first_child (rnode)), "*") != 0)
    {
        rnode = g_node_first_child (rnode);
        rdepth++;
    }
    sch_node *rschema = qschema;
    diff = qdepth - rdepth;
    while (diff--)
        rschema = sch_node_parent (rschema);
    if (!(flags & FLAGS_LEGACY_KEY_AS_OBJECT) &&
        sch_node_parent (rschema) && sch_is_list (sch_node_parent (rschema)))
    {
        /* We need to present the list rather than the key */
        rschema = sch_node_parent (rschema);
        rdepth--;
    }
    GNode *qnode = rnode;
    while (qnode->children)
        qnode = qnode->children;

    /* Handle GET RPC's */
    sch_node *rpcschema = rest_rpc_schema (qschema);
    if (rpcschema)
    {
        /* Check RPC supports GET */
        if (flags & FLAGS_RESTCONF || !sch_is_readable (rpcschema))
        {
            VERBOSE ("REST: GET RPC not supported for %s\n", path);
            error_tag = REST_E_TAG_OPER_NOT_SUPPORTED;
            rc = HTTP_CODE_NOT_SUPPORTED;
        }
        else
        {
            resp = rest_rpc (flags, qnode, rpcschema, NULL, NULL);
        }
        goto exit;
    }

    /* Get a timestamp for the root of the query path */
    apath = apteryx_node_path (rnode);
    ts = apteryx_timestamp (apath);
    free (apath);
    if (if_none_match && if_none_match[0] != '\0' &&
        ts == strtoull (if_none_match, NULL, 16))
    {
        VERBOSE ("REST: Path \"%s\" not modified since ETag:%s\n", rpath, if_none_match);
        resp = g_strdup_printf ("Status: %d\r\n"
                                "Content-Type: application/json\r\n"
                                "Content-Length: 0\r\n\r\n",
                                HTTP_CODE_NOT_MODIFIED);
        goto exit;
    }
    if (if_modified_since && if_modified_since[0] != '\0')
    {
        struct tm last_modified;
        time_t realtime;
        strptime (if_modified_since, "%a, %d %b %Y %H:%M:%S GMT", &last_modified);
        realtime = timegm (&last_modified);
        if ((time_t) (ts / 1000000) <= (realtime - g_boottime))
        {
            VERBOSE ("REST: Path \"%s\" not modified since Time:%s\n", rpath, if_modified_since);
            rc = HTTP_CODE_NOT_MODIFIED;
            resp = g_strdup_printf ("Status: %d\r\n"
                                    "Content-Type: application/json\r\n"
                                    "Content-Length: 0\r\n\r\n",
                                    HTTP_CODE_NOT_MODIFIED);
            goto exit;
        }
    }

    /* Parse the query if provided */
    if (qmark)
    {
        /* Parse the query and attach to the tree */
        if (!sch_query_to_gnode (g_schema, qschema, qnode, qmark, schflags, &schflags, &param_depth))
        {
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_INVALID_VALUE;
            goto exit;
        }
    }
    /* Without a query we may need to add a wildcard to get everything from here down */
    if (!query || ((guint) qdepth == g_node_max_height (query) && !(schflags & SCH_F_DEPTH_ONE)))
    {
        if (qschema && sch_node_child_first (qschema) && !(schflags & SCH_F_STRIP_DATA))
        {
            /* Get everything from here down if we do not already have a star */
            if (!g_node_first_child (qnode) && g_strcmp0 (APTERYX_NAME (qnode), "*") != 0)
            {
                APTERYX_NODE (qnode, g_strdup ("*"));
                DEBUG ("%*s%s\n", qdepth * 2, " ", "*");
            }
        }
    }

    /* Query the database */
    tree = apteryx_query (query);
    if (query && (schflags & SCH_F_ADD_DEFAULTS) && rschema)
    {
        GNode *rnode = get_response_node (tree, rdepth);
        sch_add_defaults (g_schema, rschema, &tree, &query, rnode, qnode, rdepth,
                          qdepth, schflags);
    }

    if (tree)
    {
        /* Get rid of any unwanted nodes */
        if (schflags & SCH_F_TRIM_DEFAULTS)
        {
            rnode = get_response_node (tree, rdepth);
            sch_traverse_tree (g_schema, rschema, rnode, schflags);
        }

        if ((schflags & SCH_F_DEPTH) && param_depth)
        {
            rnode = get_response_node (tree, rdepth);
            sch_trim_tree_by_depth (g_schema, rschema, rnode, schflags, param_depth);
        }

        /* Convert the result to JSON */
        rnode = get_response_node (tree, rdepth);
        if (rnode)
        {
            VERBOSE ("JSON:\n");
            json = sch_gnode_to_json (g_schema, rschema, rnode, schflags);
        }
        if (json)
        {
            if ((!(flags & FLAGS_JSON_FORMAT_ROOT) ||
                 (!(flags & FLAGS_RESTCONF) && qschema != rschema && sch_is_list (rschema)))
                && !json_is_string (json))
            {
                /* Chop off the root node */
                json_t *json_new = json_object_iter_value (json_object_iter (json));
                json_incref (json_new);
                json_decref (json);
                json = json_new;
            }
            if (flags & FLAGS_JSON_FORMAT_MULTI)
            {
                /* Top level array */
                json_t *json_new = json_array ();
                json_array_append_new (json_new, json);
                json = json_new;
            }
        }
        else
        {
            json = json_object();
        }
        apteryx_free_tree (tree);
    }
    else
    {
        if ((schflags & SCH_F_DEPTH) && qschema && qnode)
            json = sch_gnode_to_json (g_schema, qschema, qnode, schflags);
        else
            json = json_object();
    }

    json_string = json_dumps (json, JSON_ENCODE_ANY);
exit:
    if (logging)
        log_get_head (flags, path, remote_user, remote_addr, rc);

    if (!resp)
    {
        if (flags & FLAGS_RESTCONF && rc >= 400 && rc <= 499 && !json_string)
        {
            json_string = restconf_error (rc, error_tag);
        }
        char last_modified[128];
        time_t realtime = (time_t) (g_boottime + (ts / 1000000));
        struct tm *my_tm = gmtime (&realtime);
        strftime (last_modified, 128, "%a, %d %b %Y %H:%M:%S GMT", my_tm);
        resp = g_strdup_printf ("Status: %d\r\n"
                                "Last-Modified: %s\r\n"
                                "ETag: %" PRIX64 "\r\n"
                                "Content-Type: %s\r\n"
                                "Content-Length: %zu\r\n"
                                "\r\n" "%s", rc, last_modified, ts,
                                flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json",
                                json_string ? strlen (json_string) : 0,
                                json_string && (flags & FLAGS_METHOD_HEAD) == 0 ? json_string : "");
    }
    free (json_string);
    if (json)
        json_decref (json);
    apteryx_free_tree (query);
    free (rpath);
    return resp;
}

static bool
restconf_is_list_key_leaf_update (sch_node *api_subtree, GNode *child, GNode *tnode)
{
    sch_node *parent1 = sch_node_parent (api_subtree);
    sch_node *parent2 = sch_node_parent (parent1);   /* Might need to go up another level */
    sch_node *list_parent = NULL;
    bool key_update = false;
    bool case1 = true;

    if (parent1 && sch_is_list (parent1))
    {
        list_parent = parent1;
    }
    else if (parent2 && sch_is_list (parent2))
    {
        list_parent = parent2;
        case1 = false;
    }
    if (list_parent)
    {
        GList *keys = sch_list_keys (list_parent);
        char *list_name = sch_name (list_parent);
        if (g_strcmp0 (list_name, APTERYX_NAME (tnode)) == 0)
        {
            tnode = tnode->children;
        }
        for (GNode *node = g_node_first_sibling (tnode); !key_update && node; node = g_node_next_sibling (node))
        {
            for (GList *key = keys; !key_update && key != NULL; key = key->next)
            {
                if (g_strcmp0 ((char *)key->data, APTERYX_NAME (node)) == 0 && node->children)
                {
                    char *value = APTERYX_NAME (node->children);
                    char *path = apteryx_node_path (child);
                    char *query = case1 ? g_strdup_printf ("%s/%s", path, (char *)key->data) : g_strdup (path);
                    char *res = apteryx_get (query);
                    if (res && g_strcmp0 (res, value))
                        key_update = true;

                    g_free (res);
                    g_free (path);
                    g_free (query);
                    break;
                }
            }
        }
        g_free (list_name);
        g_list_free_full (keys, g_free);
    }
    return key_update;
}

/*
 * Adjust a data tree for the PUT case where the data is a key/value pair. The top node has to be
 * removed, and if the path includes a key value, there should be only one node under the
 * top node and this can also be removed.
 * child - either points to a node matching the first child of tree or a key under a list node
 *         that matches the first child of tree.
 * tree - points to a root node ('/'), under which is the data being PUT, which if it is a
 *        list, could have multiple children for multiple list elements in the tree.
 */
static void
_rest_adjust_tree_for_key_value (GNode *tree, GNode **child, sch_node *api_subtree)
{
    GNode *parent = (*child)->parent;
    GNode *node;
    bool child_is_key = false;
    bool is_list = sch_is_list (api_subtree);
    bool tree_parent_match = parent == NULL ? false : g_strcmp0 (APTERYX_NAME (parent), APTERYX_NAME (tree->children)) == 0;

    /* Look for parent of child that matches top of tree - this means child is a key */
    if (is_list && tree_parent_match)
    {
        child_is_key = true;
    }

    /* Adjust the tree by ditching the first node under the root node. */
    node = tree->children;
    tree->children = node->children;
    g_free (node->data);
    node->children = NULL;
    node->parent = NULL;
    g_node_destroy (node);
    for (node = tree->children; node; node = node->next)
    {
        node->parent = tree;
    }


    /* If child is key, remove it, it will be one of tree's children. */
    if (child_is_key)
    {
        /* parent must be valid, otherwise child_is_key could not be true */
        parent->children = NULL;
        (*child)->parent = NULL;
        g_free ((*child)->data);
        g_node_destroy (*child);
        *child = parent;
    }
}

/* Is the node from the module (its namespace is the module's)? */
static bool
rest_node_in_module (sch_node *node, const char *module)
{
    char *href = sch_namespace (node);
    bool found = false;
    for (GList *iter = sch_get_loaded_models (g_schema); href && iter && !found; iter = iter->next)
    {
        sch_loaded_model *model = iter->data;
        found = g_strcmp0 (model->model, module) == 0 && g_strcmp0 (model->ns_href, href) == 0;
    }
    g_free (href);
    return found;
}

/*
 * A RESTCONF PATCH body is the target resource itself (RFC 8040 4.6.1):
 * one member, named for the target by name or module:name (RFC 7951 4),
 * holding the target, or for a list instance an array of the one entry.
 * Before, the body was the contents of the target, and that is still taken.
 * Returns the contents of an RFC 8040 body, or NULL when the body is not
 * one, so is the contents already. A bare name the target also has as a
 * child is read as that child, as before; module:name is always the target.
 * Sets bad when the body names the target but does not hold it, or is an
 * object that is not a leaf target.
 */
static json_t *
restconf_patch_contents (sch_node *api_subtree, const char *data, int length, bool *bad)
{
    sch_node *parent = sch_node_parent (api_subtree);
    bool instance = parent && sch_is_list (parent);
    sch_node *resource = instance ? parent : api_subtree;
    json_t *contents = NULL;
    json_t *body;
    json_error_t error;
    const char *key;
    const char *colon;
    char *name;
    bool own;

    /* A list or leaf-list is not a target here (RFC 8040 3.5.3, 4.6.1) */
    if (sch_is_list (api_subtree) || sch_is_leaf_list (api_subtree) ||
        (parent && sch_is_leaf_list (parent)))
        return NULL;

    body = json_loadb (data, length, 0, &error);
    if (!json_is_object (body))
    {
        json_decref (body);
        return NULL;
    }
    key = json_object_size (body) == 1 ? json_object_iter_key (json_object_iter (body)) : NULL;
    colon = key ? strchr (key, ':') : NULL;
    name = sch_name (resource);
    if (!key)
    {
        own = false;
    }
    else if (colon)
    {
        char *module = g_strndup (key, colon - key);
        own = g_strcmp0 (colon + 1, name) == 0 && rest_node_in_module (resource, module);
        g_free (module);
    }
    else
    {
        own = g_strcmp0 (key, name) == 0 &&
              (sch_is_leaf (api_subtree) || !sch_node_child (api_subtree, key));
    }
    g_free (name);
    if (!own)
    {
        /* The contents of a leaf is its value, never an object */
        if (sch_is_leaf (api_subtree))
            *bad = true;
        json_decref (body);
        return NULL;
    }

    contents = json_object_get (body, key);
    if (instance)
    {
        /* The one entry of the list (RFC 7951 5.4) */
        contents = json_is_array (contents) && json_array_size (contents) == 1 ?
                   json_array_get (contents, 0) : NULL;
        if (!json_is_object (contents))
            contents = NULL;
    }
    else if (!sch_is_leaf (api_subtree) && !json_is_object (contents))
    {
        contents = NULL;
    }
    if (contents)
        json_incref (contents);
    else
        *bad = true;
    json_decref (body);
    return contents;
}

/*
 * Does the target of a RESTCONF PATCH exist? A PATCH must not create it
 * (RFC 8040 4.6). A leaf exists when it has a value, and a list entry when
 * anything is set under it; a container exists when every list entry above
 * it does.
 */
static bool
restconf_patch_target_exists (sch_node *schema, GNode *node)
{
    bool exists = true;

    if (sch_is_leaf (schema))
    {
        char *path = apteryx_node_path (node);
        char *value = apteryx_get (path);
        exists = value != NULL;
        free (value);
        free (path);
    }
    for (; exists && node && schema; node = node->parent, schema = sch_node_parent (schema))
    {
        sch_node *parent = sch_node_parent (schema);
        if (parent && sch_is_list (parent))
        {
            char *path = apteryx_node_path (node);
            char *search = g_strdup_printf ("%s/", path);
            GList *children = apteryx_search (search);
            exists = children != NULL;
            g_list_free_full (children, free);
            g_free (search);
            free (path);
        }
    }
    return exists;
}

static char *
rest_api_post (int flags, const char *path, const char *data, int length, const char *if_match,
               const char *if_unmodified_since, const char *if_none_match, const char *server_name,
               const char *server_port, const char *remote_user, const char *remote_addr)
{
    GNode *root = NULL;
    GNode *tree = NULL;
    char *apath = NULL;
    sch_node *api_subtree = NULL;
    GNode *child = NULL;
    GNode *node;
    GNode *children = NULL;
    json_t *json = NULL;
    json_error_t error;
    char *resp = NULL;
    char *error_string = NULL;
    char *location = NULL;
    char *patch_data = NULL;
    int schflags = 0;
    uint64_t ts = 0;
    bool res;
    int rc = flags & FLAGS_METHOD_POST ? HTTP_CODE_CREATED : HTTP_CODE_NO_CONTENT;
    rest_e_tag error_tag = REST_E_TAG_NONE;

    /* Parsing options - always set arrays and types */
    schflags = SCH_F_JSON_ARRAYS | SCH_F_JSON_TYPES | SCH_F_MODIFY_DATA;
    if (verbose)
        schflags |= SCH_F_DEBUG;
    if (flags & FLAGS_JSON_FORMAT_NS)
        schflags |= SCH_F_NS_MODEL_NAME;
    schflags |= SCH_F_STRIP_DATA;

    /* Generate an aperyx tree from the path */
    root = sch_path_to_gnode (g_schema, NULL, path, schflags, &api_subtree);
    if (!root || !api_subtree)
    {
        VERBOSE ("REST: Path \"%s\" not found\n", path);
        rc = HTTP_CODE_NOT_FOUND;
        error_tag = REST_E_TAG_INVALID_VALUE;
        goto exit;
    }

    /* Check if this is an RPC */
    sch_node *rpcschema = rest_rpc_schema (api_subtree);
    if (rpcschema)
        api_subtree = rpcschema;

    /* Make sure any leaf nodes are writable */
    if ((sch_is_leaf (api_subtree) && !sch_is_writable (api_subtree)))
    {
        VERBOSE ("REST: Path \"%s\" not writable\n", path);
        rc = HTTP_CODE_FORBIDDEN;
        error_tag = REST_E_TAG_ACCESS_DENIED;
        goto exit;
    }

    /* Find the end of the path node */
    child = root;
    while (child && g_node_first_child (child))
        child = g_node_first_child (child);

    if (!rpcschema)
    {
        /* Get a timestamp for the apteryx path */
        apath = apteryx_node_path (child);
        ts = apteryx_timestamp (apath);
        free (apath);
        if (if_match && if_match[0] != '\0' &&
            ts != strtoull (if_match, NULL, 16))
        {
            VERBOSE ("REST: Path \"%s\" modified since ETag:%s\n", path, if_match);
            rc = HTTP_CODE_PRECONDITION_FAILED;
            error_tag = REST_E_TAG_OPER_FAILED;
            goto exit;
        }
        if (if_none_match && if_none_match[0] != '\0' &&
            ts == strtoull (if_none_match, NULL, 16))
        {
            VERBOSE ("REST: Path \"%s\" unmodified since ETag:%s\n", path, if_none_match);
            rc = HTTP_CODE_PRECONDITION_FAILED;
            error_tag = REST_E_TAG_OPER_FAILED;
            goto exit;
        }
        if (if_unmodified_since && if_unmodified_since[0] != '\0')
        {
            struct tm last_modified;
            time_t realtime;
            strptime (if_unmodified_since, "%a, %d %b %Y %H:%M:%S GMT", &last_modified);
            realtime = timegm (&last_modified);
            if ((time_t) (ts / 1000000) > (realtime - g_boottime))
            {
                VERBOSE ("REST: Path \"%s\" modified since Time:%s\n", path, if_unmodified_since);
                rc =  HTTP_CODE_PRECONDITION_FAILED;
                error_tag = REST_E_TAG_OPER_FAILED;
                goto exit;
            }
        }
    }

    /* A RESTCONF PATCH body that is the target, not its contents (RFC 8040 4.6.1) */
    if ((flags & FLAGS_RESTCONF) && (flags & FLAGS_METHOD_PATCH) && !rpcschema && length)
    {
        bool bad = false;
        json_t *contents = restconf_patch_contents (api_subtree, data, length, &bad);
        if (bad)
        {
            VERBOSE ("RESTCONF: PATCH data \"%s\" is not the target or its contents\n", data);
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_INVALID_VALUE;
            goto exit;
        }
        if (!contents)
        {
            VERBOSE ("RESTCONF: PATCH data for \"%s\" is the target's contents, not the target\n", path);
        }
        else if (!restconf_patch_target_exists (api_subtree, child))
        {
            VERBOSE ("RESTCONF: PATCH target \"%s\" does not exist\n", path);
            json_decref (contents);
            rc = HTTP_CODE_NOT_FOUND;
            error_tag = REST_E_TAG_INVALID_VALUE;
            goto exit;
        }
        else
        {
            /* Go on with the contents, as for a body that was the contents */
            patch_data = json_dumps (contents, JSON_ENCODE_ANY | JSON_COMPACT);
            json_decref (contents);
            data = patch_data;
            length = patch_data ? strlen (patch_data) : 0;
        }
    }

    /* Run check For PUT requiring data to be a key/value object. */
    if (flags & FLAGS_PUT_KEY_VALUE_DATA && flags & FLAGS_METHOD_PUT)
    {
        char *data_resource_name;
        sch_node *parent = sch_node_parent (api_subtree);
        json_t *put_value = json_loadb (data, length, JSON_DECODE_ANY, &error);

        /* Find the data resource node name - go up one if we are at a list key node */
        if (sch_is_list (parent))
        {
            data_resource_name = sch_name (parent);
            api_subtree = parent;
        }
        else
        {
            data_resource_name = sch_name (api_subtree);
        }
        /* Its one member is the resource, by name or module:name (RFC 7951 4) */
        const char *key = json_object_size (put_value) == 1 ? json_object_iter_key (json_object_iter (put_value)) : NULL;
        const char *colon = key ? strchr (key, ':') : NULL;
        if (key && colon && g_strcmp0 (colon + 1, data_resource_name) == 0)
        {
            char *module = g_strndup (key, colon - key);
            bool own = rest_node_in_module (api_subtree, module);
            g_free (module);
            if (own)
            {
                /* The resource's own module: use its name */
                json_t *value = json_incref (json_object_get (put_value, key));
                json_decref (put_value);
                put_value = json_object ();
                json_object_set_new (put_value, data_resource_name, value);
                key = data_resource_name;
                colon = NULL;
            }
        }
        if (!key || colon || g_strcmp0 (key, data_resource_name) != 0)
        {
            VERBOSE ("RESTCONF: Data \"%s\" is not a single key:value (child=%s, schema=%s)\n", data, data_resource_name,
                     sch_name (api_subtree));
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_INVALID_VALUE;
            g_free (data_resource_name);
            json_decref (put_value);
            goto exit;
        }
        json = put_value;
        g_free (data_resource_name);
    }
    /* Parse the JSON data (support full path to leaf value) */
    else if (length && sch_is_leaf (api_subtree))
    {
        char *name;
        sch_node *pschema = sch_node_parent (api_subtree);
        json_t *value = json_loadb (data, length, JSON_DECODE_ANY, &error);
        if (!value && data && data[0] != '{' && data[0] != '[')
        {
            value = json_stringn (data, length);
        }
        if (sch_is_leaf_list (pschema))
        {
            if (json_is_integer (value))
                name = g_strdup_printf ("%" JSON_INTEGER_FORMAT, json_integer_value (value));
            else if (json_is_boolean (value))
                name = g_strdup_printf ("%s", json_is_true (value) ? "true" : "false");
            else
                name = g_strdup_printf ("%s", json_string_value (value));
        }
        else
            name = sch_name (api_subtree);
        json = json_object ();
        json_object_set_new (json, name, value);
        free (name);
        /* Jump back node */
        api_subtree = pschema;
        node = child;
        child = child->parent;
        g_node_unlink (node);
        free (node->data);
        g_node_destroy (node);
    }
    else if (length)
    {
        json = json_loadb (data, length, 0, &error);
        if (!json && rpcschema && !(flags & FLAGS_RESTCONF))
        {
            /* In non RESTCONF mode we support single input parameters without keys in RPC's */
            sch_node *ischema = sch_node_child (api_subtree, "input");
            sch_node *ichild = ischema ? sch_node_child_first (ischema) : NULL;
            if (ischema && ichild && !sch_node_next_sibling (ichild))
            {
                json_t *value = json_loadb (data, length, JSON_DECODE_ANY, &error);
                if (!value && data && data[0] != '{' && data[0] != '[')
                    value = json_stringn (data, length);
                if (value)
                {
                    char *name = sch_name (ichild);
                    json = json_object ();
                    json_object_set_new (json, name, value);
                    free (name);
                }
            }
        }
        if (!json)
        {
            ERROR ("error: on line %d: %s\n", error.line, error.text);
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_MALFORMED;
            goto exit;
        }
    }

    /* Handle rpc's */
    if (rpcschema)
    {
        resp = rest_rpc (flags, child, rpcschema, json, NULL);
        goto exit;
    }

    /* Convert to GNode and validate the data */
    if (json)
    {
        if (flags & FLAGS_PUT_KEY_VALUE_DATA && flags & FLAGS_METHOD_PUT)
        {
            tree = sch_json_to_gnode (g_schema, sch_node_parent (api_subtree), json, schflags);
        }
        else
        {
            tree = sch_json_to_gnode (g_schema, api_subtree, json, schflags);
        }
        json_decref (json);
    }

    if (tree && (flags & FLAGS_RESTCONF))
    {
        bool not_supported = false;
        if (flags & (FLAGS_METHOD_PUT | FLAGS_METHOD_PATCH))
        {
            /* For a restconf PUT or PATCH do not allow the change of an existing list key field */
            if (restconf_is_list_key_leaf_update (api_subtree, child, tree->children))
            {
                not_supported = true;
            }
        }

        if (flags & (FLAGS_METHOD_PATCH | FLAGS_METHOD_POST) &&
            sch_is_leaf_list (api_subtree))
        {
            /* A leaf list entry should be fully defined in the data portion of the set */
            not_supported = true;
        }

        if (not_supported)
        {
            apteryx_free_tree (tree);
            tree = NULL;
            rc = HTTP_CODE_NOT_SUPPORTED;
            error_tag = REST_E_TAG_OPER_NOT_SUPPORTED;
            goto exit;
        }
    }

    /* Check parsing succeeded and we have input when required */
    if (!tree)
    {
        switch (sch_last_err ())
        {
        case SCH_E_NOSCHEMANODE:
            rc = HTTP_CODE_NOT_FOUND;
            error_tag = REST_E_TAG_INVALID_VALUE;
            break;
        case SCH_E_NOTREADABLE:
        case SCH_E_NOTWRITABLE:
            rc = HTTP_CODE_FORBIDDEN;
            error_tag = REST_E_TAG_ACCESS_DENIED;
            break;
        default:
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_INVALID_VALUE;
            break;
        }
        goto exit;
    }

    /* Adjust tree and child if it's a PUT with KEY/VALUE */
    if (flags & FLAGS_PUT_KEY_VALUE_DATA && flags & FLAGS_METHOD_PUT)
    {
        _rest_adjust_tree_for_key_value (tree, &child, api_subtree);
    }

    /* Check for replace  - don't traverse tree if PUT is just setting a leaf */
    if (flags & FLAGS_PUT_REPLACE && flags & FLAGS_METHOD_PUT)
    {
        if (!sch_is_leaf (api_subtree))
        {
            sch_traverse_tree (g_schema, api_subtree, tree, schflags | SCH_F_ADD_MISSING_NULL);
        }
    }

    /* Write the combined tree to apteryx */
    child->children = tree->children;
    children = tree->children;
    tree->children = NULL;

    /* Fixup the parent pointers for the children that now in the root tree */
    for (GNode *cnode = child->children; cnode; cnode = cnode->next)
        cnode->parent = child;

    if ((flags & FLAGS_CONDITIONS) &&
        (flags & (FLAGS_METHOD_PUT | FLAGS_METHOD_PATCH | FLAGS_METHOD_POST)))
    {
        if (!sch_apply_conditions (g_schema, NULL, root, schflags))
        {
            rc = HTTP_CODE_NOT_FOUND;
            error_tag = REST_E_TAG_INVALID_VALUE;
            goto exit;
        }
    }

    if (flags & FLAGS_RESTCONF && flags & FLAGS_METHOD_POST)
    {
        res = apteryx_cas_tree (root, 0);
        if (res)
            location = g_strdup_printf ("https://%s:%s%s/%s", server_name, server_port,
                                        path, APTERYX_NAME (children));
    }
    else
        res = apteryx_set_tree (root);
    if (res)
    {
        rc = flags & FLAGS_METHOD_POST ? HTTP_CODE_CREATED : HTTP_CODE_NO_CONTENT;
    }
    else if (errno == -EBUSY)
    {
        rc = HTTP_CODE_CONFLICT;
        error_tag = REST_E_TAG_DATA_EXISTS;
    }
    else
    {
        rc = HTTP_CODE_FORBIDDEN;
        error_tag = REST_E_TAG_ACCESS_DENIED;
    }

exit:
    if (logging)
        log_post_put_patch (flags, path, root, remote_user, remote_addr, rc);

    if (!resp)
    {
        if (flags & FLAGS_RESTCONF && rc >= 400 && rc <= 499)
        {
            error_string = restconf_error (rc, error_tag);
        }
        if (location)
        {
            resp = g_strdup_printf ("Status: %d\r\n"
                                    "Content-Type: %s\r\n"
                                    "Content-Length: %zu\r\n"
                                    "Location: %s\r\n"
                                    "\r\n" "%s", rc,
                                    flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json",
                                    error_string ? strlen (error_string) : 0,
                                    location, error_string ? : "");
            g_free (location);
        }
        else
            resp = g_strdup_printf ("Status: %d\r\n"
                                    "Content-Type: %s\r\n"
                                    "Content-Length: %zu\r\n"
                                    "\r\n" "%s", rc,
                                    flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json",
                                    error_string ? strlen (error_string) : 0,
                                    error_string ? : "");
    }
    free (error_string);
    free (patch_data);
    apteryx_free_tree (tree);
    apteryx_free_tree (root);
    return resp;
}

/* Implemented by doing a query and setting all data to NULL */
static char *
rest_api_delete (int flags, const char *path, const char *remote_user, const char *remote_addr)
{
    sch_node *api_subtree = NULL;
    char *error_string = NULL;
    char *resp = NULL;
    char *name = NULL;
    int rc = HTTP_CODE_NO_CONTENT;
    rest_e_tag error_tag = REST_E_TAG_NONE;
    int schflags = SCH_F_MODIFY_DATA; /* We are going to modify the tree */

    /* Parsing options */
    if (verbose)
        schflags |= SCH_F_DEBUG;
    if (flags & FLAGS_JSON_FORMAT_ARRAYS)
        schflags |= SCH_F_JSON_ARRAYS;
    if (flags & FLAGS_JSON_FORMAT_TYPES)
        schflags |= SCH_F_JSON_TYPES;
    if (flags & FLAGS_JSON_FORMAT_NS)
        schflags |= SCH_F_NS_MODEL_NAME;
    if (flags & FLAGS_CONFIG_ONLY)
        schflags |= SCH_F_CONFIG; /* We only want to delete config-nodes */

    /* Generate an aperyx query from the path */
    GNode *query = sch_path_to_gnode (g_schema, NULL, path, schflags, &api_subtree);
    if (!query || !api_subtree)
    {
        VERBOSE ("REST: Path \"%s\" not found\n", path);
        rc = HTTP_CODE_NOT_FOUND;
        error_tag = REST_E_TAG_INVALID_VALUE;
        goto exit;
    }
    if (sch_is_leaf (api_subtree) && !sch_is_writable (api_subtree))
    {
        VERBOSE ("REST: Path \"%s\" not writable\n", path);
        apteryx_free_tree (query);
        rc = HTTP_CODE_FORBIDDEN;
        error_tag = REST_E_TAG_ACCESS_DENIED;
        goto exit;
    }

    int query_depth = g_node_max_height (query);

    /* Handle DELETE RPC's */
    sch_node *rpcschema = rest_rpc_schema (api_subtree);
    if (rpcschema)
    {
        /* Do not support DELETE when using pure restconf */
        if (flags & FLAGS_RESTCONF)
        {
            error_tag = REST_E_TAG_OPER_NOT_SUPPORTED;
            rc = HTTP_CODE_NOT_SUPPORTED;
        }
        else
        {
            resp = rest_rpc (flags, get_response_node (query, query_depth), rpcschema, NULL, NULL);
        }
        apteryx_free_tree (query);
        goto exit;
    }

    /* We may want to get everything from here down */
    if (sch_node_child_first (api_subtree))
    {
        GNode *child = query;
        while (child->children)
            child = child->children;
        /* Get everything from here down if we do not already have a star */
        if (g_strcmp0 (APTERYX_NAME (child), "*") != 0)
        {
            DEBUG ("%*s%s\n", g_node_max_height (query) * 2, " ", "*");
            APTERYX_NODE (child, g_strdup ("*"));
        }
    }

    /* Query the database */
    GNode *tree = apteryx_query (query);
    apteryx_free_tree (query);
    if (tree)
    {
        /* Set all leaves to NULL if we are allowed */
        GNode *rnode = get_response_node (tree, query_depth);

        /* Special treatment is required for the deletion of a leaf list item */
        if (api_subtree && sch_is_leaf (api_subtree) && (name = sch_name (api_subtree)) &&
            sch_is_leaf_list (sch_node_parent (api_subtree)) &&
            g_strcmp0 (name, "*") == 0)
        {
            if (rnode && rnode->children->data)
            {
                free (rnode->children->data);
                rnode->children->data = g_strdup ("");
                if (apteryx_set_tree (tree))
                {
                    rc = HTTP_CODE_NO_CONTENT;
                }
                else
                {
                    rc = HTTP_CODE_BAD_REQUEST;
                    error_tag = REST_E_TAG_INVALID_VALUE;
                }
            }
        }
        else if (!sch_traverse_tree (g_schema, api_subtree, rnode, schflags | SCH_F_SET_NULL))
        {
            rc = HTTP_CODE_FORBIDDEN;
            error_tag = REST_E_TAG_ACCESS_DENIED;
        }
        else if (g_node_max_height (tree) <= (guint) query_depth)
        {
            if (flags & FLAGS_RESTCONF)
            {
                rc = HTTP_CODE_NOT_FOUND;
                error_tag = REST_E_TAG_INVALID_VALUE;
            }
            else
            {
                /* Non-RESTCONF DELETE is idempotent: nothing to delete is success */
                rc = HTTP_CODE_NO_CONTENT;
            }
        }
        else if (apteryx_set_tree (tree))
        {
            rc = HTTP_CODE_NO_CONTENT;
        }
        else
        {
            rc = HTTP_CODE_BAD_REQUEST;
            error_tag = REST_E_TAG_INVALID_VALUE;
        }
        g_free (name);

        if (logging)
            log_delete (flags, path, tree, remote_user, remote_addr, rc);

        apteryx_free_tree (tree);
    }
    else if (logging)
        log_delete (flags, path, NULL, remote_user, remote_addr, rc);

exit:
    if (!resp)
    {
        if (flags & FLAGS_RESTCONF && rc >= 400 && rc <= 499)
        {
            error_string = restconf_error (rc, error_tag);
        }
        resp = g_strdup_printf ("Status: %d\r\n"
                                "Content-Type: %s\r\n"
                                "Content-Length: %zu\r\n"
                                "\r\n" "%s", rc,
                                flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json",
                                error_string ? strlen (error_string) : 0,
                                error_string ? : "");
        free (error_string);
    }
    return resp;
}

static bool
rest_option_check_children (sch_node *schema)
{
    for (sch_node *s = sch_node_child_first (schema); s; s = sch_node_next_sibling (s))
    {
        if (sch_is_writable (s))
            return true;

        if (rest_option_check_children (s))
            return true;
    }
    return false;
}

static char *
rest_api_options (int flags, const char *path)
{
    sch_node *schema;
    sch_ns *ns;
    char *resp = NULL;
    char *error_string = NULL;
    char *options = NULL;
    char *key;
    char *colon;
    char *_path;
    char *ptr;
    int len = 0;
    int rc = HTTP_CODE_NOT_FOUND;
    bool read_write = false;

    if (!path)
        return NULL;

    _path = g_strdup (path);
    ptr = strchr (_path, '=');

    /* Substitute key equals value with a slash to make the sch_lookup work */
    while (ptr)
    {
        *ptr = '/';
        ptr = strchr (ptr, '=');
    }

    ptr = _path;
    if (ptr[0] == '/')
    {
        ptr++;
    }

    key = strchr (ptr, '/');
    if (key)
    {
        len = key - ptr;
        key = g_strndup (ptr, len);
    }
    else
    {
        key = g_strdup (ptr);
    }

    colon = strchr (key, ':');
    if (colon)
    {
        *colon = '\0';
        colon++;
        ptr += colon - key;
    }

    ns = sch_lookup_ns (g_schema, NULL, key, SCH_F_NS_MODEL_NAME, false);
    schema = sch_lookup_with_ns (g_schema, ns, ptr);
    g_free (_path);
    g_free (key);

    if (schema)
    {
        if (!sch_is_leaf (schema))
        {
            read_write = rest_option_check_children (schema);
        }
        else
        {
            read_write = sch_is_writable (schema);
        }
        options = g_strdup_printf ("%s%s%s", sch_is_readable (schema) ? "GET,HEAD,OPTIONS" : "",
                                    read_write ? "," : "",
                                    read_write ? "POST,PUT,PATCH,DELETE" : "");
        rc = HTTP_CODE_OK;
    }

    if (rc == HTTP_CODE_OK)
    {
        resp = g_strdup_printf ("Status: %u\r\n"
                                "Allow: %s\r\n"
                                "Accept-Patch: %s\r\n"
                                "Content-Type: text/html\r\n"
                                "Content-Length: 0\r\n"
                                "\r\n", rc, options,
                                flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json");
        g_free (options);
    }
    else
    {
        if (flags & FLAGS_RESTCONF)
        {
            error_string = restconf_error (rc, REST_E_TAG_INVALID_VALUE);
        }
        resp = g_strdup_printf ("Status: %d\r\n"
                                "Content-Type: %s\r\n"
                                "Content-Length: %zu\r\n"
                                "\r\n" "%s", rc,
                                flags & FLAGS_RESTCONF ? "application/yang-data+json" : "application/json",
                                error_string ? strlen (error_string) : 0,
                                error_string ? : "");
        free (error_string);
    }
    return resp;
}

typedef struct WatchRequest
{
    req_handle handle;
    int flags;
    sch_instance *schema;       /* The data models api is in */
    sch_node *api;
    char *path;
    char *wpath;
} WatchRequest;
static GList *g_watch_requests = NULL;
static pthread_mutex_t g_watch_lock = PTHREAD_MUTEX_INITIALIZER;

static bool
watch_callback (GNode * root, void *arg)
{
    WatchRequest *req = (WatchRequest *) arg;
    GNode *node;
    json_t *json;
    char *data;
    int schflags = 0;

    /* Protect the watch request list */
    pthread_mutex_lock (&g_watch_lock);

    /* Make sure the request is still valid */
    if (!g_list_find (g_watch_requests, req))
    {
        ERROR ("REST: Watch callback no longer valid\n");
        goto exit;
    }

    VERBOSE ("REST(%p): Watch callback for \"%s\"\n", req->handle, req->path);

    /* Find the node representing the requested data */
    node = apteryx_path_node (root, req->path);
    if (!node)
    {
        ERROR ("REST(%p): Watch callback could not find requested node in data\n", req->handle);
        goto exit;
    }

    /* Convert the data to json from the expected path offset */
    if (verbose)
        schflags |= SCH_F_DEBUG;
    if (req->flags & FLAGS_JSON_FORMAT_ARRAYS)
        schflags |= SCH_F_JSON_ARRAYS;
    if (req->flags & FLAGS_JSON_FORMAT_TYPES)
        schflags |= SCH_F_JSON_TYPES;
    if (req->flags & FLAGS_JSON_FORMAT_NS)
        schflags |= (SCH_F_NS_MODEL_NAME|SCH_F_NS_PREFIX);
    if (req->flags & FLAGS_CONDITIONS)
        schflags |= SCH_F_CONDITIONS;

    json = sch_gnode_to_json (req->schema, req->api, node, schflags);
    if (!json || (data = json_dumps (json, JSON_ENCODE_ANY)) == NULL)
    {
        ERROR ("REST(%p): Failed to convert watch callback data to json\n", req->handle);
        if (json)
            json_decref (json);
        goto exit;
    }

    /* Send the event */
    if (req->flags & FLAGS_EVENT_STREAM)
        send_response (req->handle, "data: ", false);
    send_response (req->handle, data, false);
    /* SSE detects end of data via an empty line */
    if (req->flags & FLAGS_EVENT_STREAM)
        send_response (req->handle, "\r\n\r\n", true);
    else
        send_response (req->handle, "\r\n", true);
    json_decref (json);
    free (data);

exit:
    pthread_mutex_unlock (&g_watch_lock);
    apteryx_free_tree (root);
    return true;
}

static void
rest_api_watch (req_handle handle, int flags, const char *path)
{
    sch_node *api_subtree = sch_lookup (g_schema, path);
    if (!api_subtree)
    {
        char *resp = g_strdup_printf ("Status: 404\r\n"
                                      "Content-Type: text/html\r\n\r\n"
                                      "The requested URL %s was not found on this server.\n",
                                      path);
        send_response (handle, resp, false);
        g_free (resp);
        return;
    }

    WatchRequest *req = g_malloc0 (sizeof (WatchRequest));
    req->handle = handle;
    req->flags = flags | FLAGS_JSON_FORMAT_ARRAYS | FLAGS_JSON_FORMAT_TYPES;
    req->schema = sch_ref (g_schema);
    req->api = api_subtree;
    req->path = g_strdup (path);
    if (sch_is_leaf (api_subtree))
        req->wpath = g_strdup (path);
    else
        req->wpath = g_strdup_printf ("%s/*", path);
    DEBUG ("REST(%p): Adding watch for \"%s\"\n", req->handle, path);
    pthread_mutex_lock (&g_watch_lock);
    g_watch_requests = g_list_append (g_watch_requests, req);
    pthread_mutex_unlock (&g_watch_lock);
    add_callback (APTERYX_WATCHERS_PATH, req->wpath, (void *) watch_callback, true,
                  (void *) req, 1, 0);

    /* Response */
    send_response (handle, "Status: 200\r\n", false);
    send_response (handle, "Connection: 'keep-alive'\r\n", false);
    if (flags & FLAGS_APPLICATION_STREAM)
        send_response (handle, "Content-type: application/stream+json\r\n", false);
    else
        send_response (handle, "Content-type: text/event-stream\r\n", false);
    send_response (handle, "Cache-Control: 'no-cache'\r\n", false);
    send_response (handle, "\r\n", true);

    /* Initial data */
    GNode *query = sch_path_to_query (g_schema, NULL, path, 0);
    GNode *tree = query ? apteryx_query (query) : NULL;
    if (query)
        apteryx_free_tree (query);
    if (tree)
    {
        watch_callback (tree, (void *) req);
    }
    else
    {
        /* Send some empty lines to force the web server
           to respond to the client */
        send_response (handle, "\r\n\r\n", true);
    }

    while (is_connected (req->handle, false))
    {
        /* still alive */
    }
    DEBUG ("REST(%p): Removing watch for \"%s\"\n", req->handle, path);
    pthread_mutex_lock (&g_watch_lock);
    g_watch_requests = g_list_remove (g_watch_requests, req);
    pthread_mutex_unlock (&g_watch_lock);
    delete_callback (APTERYX_WATCHERS_PATH, req->wpath, (void *) watch_callback, (void *) req);
    sch_free (req->schema);
    g_free (req->path);
    g_free (req->wpath);
    g_free (req);
}

/* HTTP bindings declared by RPC handlers. See README.md, HTTP Bindings */
typedef struct
{
    int method;
    gchar **segments;
    int literals;
    char *target;
    gchar **keys;
    char *body;
    char *output;
} rest_binding;

static GList *g_bindings = NULL;

static int
rest_binding_method (const char *method)
{
    static const struct { const char *name; int flag; } methods[] = {
        { "GET", FLAGS_METHOD_GET }, { "POST", FLAGS_METHOD_POST },
        { "PUT", FLAGS_METHOD_PUT }, { "PATCH", FLAGS_METHOD_PATCH },
        { "DELETE", FLAGS_METHOD_DELETE },
    };
    for (size_t i = 0; i < sizeof (methods) / sizeof (methods[0]); i++)
        if (g_strcmp0 (method, methods[i].name) == 0)
            return methods[i].flag;
    return 0;
}

/* The index of {name} in the URL, or -1 */
static int
rest_binding_field (gchar **segments, const char *name)
{
    for (int i = 0; segments[i]; i++)
        if (segments[i][0] == '{' && strlen (segments[i]) == strlen (name) + 2 &&
            strncmp (segments[i] + 1, name, strlen (name)) == 0)
            return i;
    return -1;
}

static void
rest_binding_free (gpointer data)
{
    rest_binding *binding = data;
    g_strfreev (binding->segments);
    g_free (binding->target);
    g_strfreev (binding->keys);
    g_free (binding->body);
    g_free (binding->output);
    g_free (binding);
}

/* Whether two bindings match the same requests: the same method and literal segments */
static bool
rest_binding_same (rest_binding *a, rest_binding *b)
{
    int i;

    if (a->method != b->method)
        return false;
    for (i = 0; a->segments[i] && b->segments[i]; i++)
    {
        if ((a->segments[i][0] == '{') != (b->segments[i][0] == '{'))
            return false;
        if (a->segments[i][0] != '{' && strcmp (a->segments[i], b->segments[i]) != 0)
            return false;
    }
    return !a->segments[i] && !b->segments[i];
}

/* Bind a method and URL to the RPC or action at target, whose '*'s are the
   URL's keys fields. Returns false if the binding is invalid, or its method and URL
   are already bound */
bool
rest_binding_add (const char *method, const char *url, const char *target, const char *body,
                  const char *output, gchar **keys)
{
    int flag = rest_binding_method (method);
    int stars = 0;
    rest_binding *binding;

    if (!flag || !url || url[0] != '/' || !target)
        return false;
    for (const char *c = target; *c; c++)
        if (*c == '*')
            stars++;
    if (stars != (keys ? (int) g_strv_length (keys) : 0))
        return false;
    binding = g_malloc0 (sizeof (rest_binding));
    binding->segments = g_strsplit (url + 1, "/", -1);
    for (int i = 0; keys && keys[i]; i++)
    {
        if (rest_binding_field (binding->segments, keys[i]) < 0)
        {
            g_strfreev (binding->segments);
            g_free (binding);
            return false;
        }
    }
    for (int i = 0; binding->segments[i]; i++)
        if (binding->segments[i][0] != '{')
            binding->literals++;
    binding->method = flag;
    for (GList *iter = g_bindings; iter; iter = iter->next)
    {
        rest_binding *other = iter->data;
        if (rest_binding_same (binding, other))
        {
            ERROR ("REST: %s %s is already bound to %s, not to %s\n", method, url, other->target, target);
            g_strfreev (binding->segments);
            g_free (binding);
            return false;
        }
    }
    binding->target = g_strdup (target);
    binding->keys = g_strdupv (keys);
    binding->body = g_strdup (body);
    binding->output = g_strdup (output);
    g_bindings = g_list_append (g_bindings, binding);
    return true;
}

void
rest_bindings_shutdown (void)
{
    g_list_free_full (g_bindings, rest_binding_free);
    g_bindings = NULL;
}

/* The most literal segments win */
static rest_binding *
rest_binding_find (int flags, gchar **segments)
{
    rest_binding *best = NULL;

    for (GList *iter = g_bindings; iter; iter = iter->next)
    {
        rest_binding *binding = iter->data;
        int i;
        if (!(flags & binding->method))
            continue;
        for (i = 0; binding->segments[i] && segments[i]; i++)
        {
            if (binding->segments[i][0] == '{' ? segments[i][0] == '\0'
                                                : g_strcmp0 (binding->segments[i], segments[i]) != 0)
                break;
        }
        if (binding->segments[i] || segments[i])
            continue;
        if (!best || binding->literals > best->literals)
            best = binding;
    }
    return best;
}

/* The target with its '*'s from the URL (as given, still percent-encoded) */
static char *
rest_binding_target (rest_binding *binding, gchar **segments)
{
    GString *path = g_string_new (NULL);
    int key = 0;

    for (const char *c = binding->target; *c; c++)
    {
        if (*c == '*')
            g_string_append (path, segments[rest_binding_field (binding->segments, binding->keys[key++])]);
        else
            g_string_append_c (path, *c);
    }
    return g_string_free (path, false);
}

static bool
rest_binding_is_key (rest_binding *binding, const char *name)
{
    for (int i = 0; binding->keys && binding->keys[i]; i++)
        if (g_strcmp0 (binding->keys[i], name) == 0)
            return true;
    return false;
}

/* A URL value, as a one-element array if its field is a leaf-list */
static json_t *
rest_binding_value (sch_node *ischema, const char *name, const char *value)
{
    sch_node *schema = ischema ? sch_node_child (ischema, name) : NULL;

    if (schema && sch_is_leaf_list (schema))
    {
        json_t *array = json_array ();
        json_array_append_new (array, json_string (value));
        return array;
    }
    return json_string (value);
}

/* The input: the body, then the URL's fields (which win), then the query (which does not).
   A query field given more than once fills a leaf-list, or else the first one counts */
static json_t *
rest_binding_input (rest_binding *binding, sch_node *ischema, gchar **segments,
                    const char *query, const char *data, int length, char **message)
{
    json_t *input = NULL;

    if (binding->body && data && length)
    {
        json_error_t error;
        json_t *body = json_loadb (data, length, JSON_DECODE_ANY, &error);
        if (body && g_strcmp0 (binding->body, "*") == 0 && json_is_object (body))
            input = body;
        else if (body && g_strcmp0 (binding->body, "*") != 0)
        {
            input = json_object ();
            json_object_set_new (input, binding->body, body);
        }
        else
        {
            *message = body ? g_strdup ("Invalid JSON: an object was expected") :
                g_strdup_printf ("Invalid JSON: %s", error.text);
            VERBOSE ("REST: %s\n", *message);
            json_decref (body);
            return NULL;
        }
    }
    if (!input)
        input = json_object ();
    for (int i = 0; binding->segments[i]; i++)
    {
        const char *seg = binding->segments[i];
        if (seg[0] != '{')
            continue;
        char *name = g_strndup (seg + 1, strlen (seg) - 2);
        char *value = rest_binding_is_key (binding, name) ? NULL : g_uri_unescape_string (segments[i], NULL);
        if (value)
            json_object_set_new (input, name, rest_binding_value (ischema, name, value));
        g_free (value);
        g_free (name);
    }
    if (query)
    {
        gchar **params = g_strsplit (query, "&", -1);
        json_t *fields = json_object ();
        const char *name;
        json_t *value;
        for (int i = 0; params[i]; i++)
        {
            char *eq = strchr (params[i], '=');
            if (!eq || eq == params[i])
                continue;
            *eq = '\0';
            for (char *c = eq + 1; *c; c++)
                if (*c == '+')
                    *c = ' ';
            char *pname = g_uri_unescape_string (params[i], NULL);
            char *pvalue = g_uri_unescape_string (eq + 1, NULL);
            json_t *old = pname ? json_object_get (fields, pname) : NULL;
            if (pname && pvalue && json_is_array (old))
                json_array_append_new (old, json_string (pvalue));
            else if (pname && pvalue && !old)
                json_object_set_new (fields, pname, rest_binding_value (ischema, pname, pvalue));
            g_free (pname);
            g_free (pvalue);
        }
        json_object_foreach (fields, name, value)
        {
            if (!json_object_get (input, name))
                json_object_set (input, name, value);
        }
        json_decref (fields);
        g_strfreev (params);
    }
    return input;
}

/* Call the RPC or action a request is bound to, with the request's method */
static char *
rest_binding_call (int flags, const char *rpath, const char *path, const char *data, int length)
{
    const char *query = strchr (path, '?');
    char *url = g_strdup_printf ("%s%.*s", rpath, (int) (query ? query - path : (long) strlen (path)), path);
    gchar **segments = g_strsplit (url + 1, "/", -1);
    rest_binding *binding = rest_binding_find (flags, segments);
    sch_node *subtree = NULL;
    sch_node *rpcschema = NULL;
    GNode *root = NULL;
    json_t *input;
    char *target = NULL;
    char *resp = NULL;
    char *message = NULL;
    char *body = NULL;
    int rc = HTTP_CODE_BAD_REQUEST;

    if (!binding)
        goto exit;
    target = rest_binding_target (binding, segments);
    root = sch_path_to_gnode (g_schema, NULL, target, SCH_F_NS_MODEL_NAME, &subtree);
    rpcschema = root && subtree ? rest_rpc_schema (subtree) : NULL;
    if (!rpcschema)
    {
        ERROR ("REST: Binding target \"%s\" is not an RPC\n", target);
        rc = HTTP_CODE_INTERNAL_SERVER_ERROR;
        goto error;
    }
    input = rest_binding_input (binding, sch_node_child (rpcschema, "input"), segments,
                                query ? query + 1 : NULL, data, length, &message);
    if (!input)
        goto error;
    VERBOSE ("REST: %s bound to %s\n", url, target);
    GNode *node = root;
    while (g_node_first_child (node))
        node = g_node_first_child (node);
    if (!json_object_size (input))
    {
        json_decref (input);
        input = NULL;
    }
    resp = rest_rpc (flags | FLAGS_JSON_FORMAT_NS | FLAGS_RPC_BINDING, node, rpcschema, input,
                     binding->output);
    goto exit;

error:
    if (message)
    {
        json_t *json = json_object ();
        json_object_set_new (json, "message", json_string (message));
        body = json_dumps (json, 0);
        json_decref (json);
    }
    resp = g_strdup_printf ("Status: %d\r\n"
                            "Content-Type: application/json\r\n"
                            "Content-Length: %zu\r\n"
                            "\r\n" "%s", rc,
                            body ? strlen (body) : 0,
                            body ? : "");
    free (body);
exit:
    g_free (message);
    if (root)
        apteryx_free_tree (root);
    g_free (target);
    g_strfreev (segments);
    g_free (url);
    return resp;
}

static void
rest_api_request (req_handle handle, int flags, const char *rpath, const char *path,
          const char *if_match, const char *if_none_match,
          const char *if_modified_since, const char *if_unmodified_since,
          const char *server_name, const char *server_port,
          const char *remote_addr, const char *remote_user,
          const char *data, int length)
{
    char *resp = NULL;

    VERBOSE ("REQ:\n[0x%x] %s\n", flags, path);

    if (data && data[0])
    {
        VERBOSE ("%s\n", data);
    }

    /* Process method */
    path = path + strlen (rpath);
    if (!(flags & FLAGS_RESTCONF) && g_bindings)
        resp = rest_binding_call (flags, rpath, path, data, length);
    if (resp)
    {
        VERBOSE ("RESP:\n%s\n", resp);
        send_response (handle, resp, false);
        g_free (resp);
        return;
    }
    if (flags & FLAGS_RESTCONF)
    {
        json_t *json = NULL;
        int rc = HTTP_CODE_OK;
        if (g_ascii_strncasecmp (path, "/data", strlen("/data")) == 0)
            path += strlen ("/data");
        else if (flags & FLAGS_METHOD_GET && g_strcmp0 (path, "/operations") == 0)
        {
            json = json_object();
            json_t *obj = json_object ();
            sch_node *schema = sch_lookup (g_schema, path);
            sch_node *child = schema ? sch_node_child_first (schema) : NULL;
            while (child)
            {
                char *name = sch_name (child);
                char *model = sch_model (child, false);
                char *fname = g_strdup_printf ("%s:%s", model, name);
                char *rpcpath = g_strdup_printf ("%s/operations/%s", rpath, fname);
                json_object_set_new (obj, fname, json_string (rpcpath));
                free (rpcpath);
                free (fname);
                free (model);
                free (name);
                child = sch_node_next_sibling (child);
            }
            json_object_set_new (json, "ietf-restconf:operations", obj);
        }
        else if (flags & FLAGS_METHOD_GET && g_strcmp0 (path, "/yang-library-version") == 0)
        {
            json = json_object();
            json_object_set_new (json, "yang-library-version", json_string ("2019-01-04"));
        }
        else if (flags & FLAGS_METHOD_GET && path[0] == '\0')
        {
            json = json_object();
            json_t *obj = json_object();
            json_object_set_new (obj, "data", json_object ());
            json_object_set_new (obj, "operations", json_object ());
            json_object_set_new (obj, "yang-library-version", json_string ("2019-01-04"));
            char *root_resource = g_strdup_printf ("ietf-restconf:%s", rpath + 1);
            json_object_set_new (json, root_resource, obj);
            free (root_resource);
        }
        if (json)
        {
            char *json_str = json_dumps (json, 0);
            resp = g_strdup_printf ("Status: %d\r\n"
                                    "Content-Type: application/yang-data+json\r\n"
                                    "Content-Length: %zu\r\n"
                                    "\r\n" "%s",
                                    rc,
                                    json_str ? strlen (json_str) : 0,
                                    json_str ? : "");
            free (json_str);
            json_decref (json);
            VERBOSE ("RESP:\n%s\n", resp);
            send_response (handle, resp, false);
            g_free (resp);
            return;
        }
    }
    if (flags & FLAGS_METHOD_GET || flags & FLAGS_METHOD_HEAD)
    {
        if (strcmp (path, ".xml") == 0)
        {
            rest_api_xml (handle);
            return;
        }
        else if (strcmp (path, ".html") == 0)
        {
            rest_api_html (handle);
            return;
        }
        else if (flags & (FLAGS_EVENT_STREAM | FLAGS_APPLICATION_STREAM))
        {
            rest_api_watch (handle, flags, path);
            return;
        }
        else if (strlen (path) && path[strlen (path) - 1] == '/')
            resp = rest_api_search (flags, path, if_none_match, if_modified_since,
                                    remote_user, remote_addr);
        else
            resp = rest_api_get (flags, path, if_none_match, if_modified_since,
                                 remote_user, remote_addr);
    }
    else if (flags & (FLAGS_METHOD_POST|FLAGS_METHOD_PUT|FLAGS_METHOD_PATCH))
        resp = rest_api_post (flags, path, data, length, if_match, if_unmodified_since,
                              if_none_match, server_name, server_port, remote_user, remote_addr);
    else if (flags & FLAGS_METHOD_DELETE)
        resp = rest_api_delete (flags, path, remote_user, remote_addr);
    else if (flags & FLAGS_METHOD_OPTIONS)
        resp = rest_api_options (flags, path);

    if (!resp)
    {
        resp = g_strdup_printf ("Status: 501\r\n"
                                "Content-Type: text/html\r\n\r\n"
                                "Operation not implemented for \"%s\".\n",
                                path);
    }

    VERBOSE ("RESP:\n%s\n", resp);
    send_response (handle, resp, false);
    g_free (resp);
    return;
}

void
rest_api (req_handle handle, int flags, const char *rpath, const char *path,
          const char *if_match, const char *if_none_match,
          const char *if_modified_since, const char *if_unmodified_since,
          const char *server_name, const char *server_port,
          const char *remote_addr, const char *remote_user,
          const char *data, int length)
{
    t_schema = schema_hold ();
    rest_api_request (handle, flags, rpath, path, if_match, if_none_match,
                      if_modified_since, if_unmodified_since, server_name, server_port,
                      remote_addr, remote_user, data, length);
    sch_free (t_schema);
    t_schema = NULL;
}

/* The value of a leaf of a tree, or NULL */
static const char *
tree_leaf (GNode *tree, const char *name)
{
    for (GNode *child = tree ? tree->children : NULL; child; child = child->next)
    {
        if (g_strcmp0 (APTERYX_NAME (child), name) == 0)
            return APTERYX_HAS_VALUE (child) ? APTERYX_VALUE (child) : NULL;
    }
    return NULL;
}

/* Log the modules a YANG library lists that are not loaded */
static void
log_missing (sch_instance *schema, GHashTable *modules)
{
    GHashTableIter iter;
    gpointer model;

    g_hash_table_iter_init (&iter, modules);
    while (g_hash_table_iter_next (&iter, &model, NULL))
    {
        bool found = false;

        for (GList *l = sch_get_loaded_models (schema); l && !found; l = l->next)
            found = g_strcmp0 (((sch_loaded_model *) l->data)->model, model) == 0;
        if (!found)
            DEBUG ("REST: no model \"%s\" (in the YANG library)\n", (char *) model);
    }
}

/**
 * Load the data models the YANG library (/yang-library) lists, with the
 * features it enables, and note its content-id; or with --all-models every
 * model with every feature. With no YANG library (until what decides what the
 * device offers writes it), there are none: only what is in no model is
 * loaded.
 */
static sch_instance *
schema_load (void)
{
    GNode *library;
    GHashTable *modules;
    sch_instance *schema;

    if (g_all_models)
        return sch_load_modules (g_models_path, NULL);

    library = apteryx_get_tree (SCH_YANG_LIBRARY_PATH);
    modules = sch_yang_library_modules (library);
    if (!modules)
        modules = g_hash_table_new (g_str_hash, g_str_equal);
    schema = sch_load_modules (g_models_path, modules);
    if (schema)
    {
        g_free (g_content_id);
        g_content_id = g_strdup (tree_leaf (library, "content-id"));
        if (g_content_id)
        {
            DEBUG ("REST: loaded the models in the YANG library (%s)\n", g_content_id);
        }
        else
        {
            DEBUG ("REST: no YANG library, so no models\n");
        }
        log_missing (schema, modules);
    }
    g_hash_table_destroy (modules);
    apteryx_free_tree (library);
    return schema;
}

/**
 * The YANG library has changed: load the data models it lists. Requests in
 * progress go on with the models they started with.
 */
static bool
yang_library_changed (const char *path, const char *value)
{
    sch_instance *schema;
    sch_instance *old;

    (void) path;
    g_mutex_lock (&g_reload_lock);
    if (!value || g_strcmp0 (value, g_content_id) == 0)
    {
        g_mutex_unlock (&g_reload_lock);
        return true;
    }
    schema = schema_load ();
    if (!schema)
    {
        ERROR ("REST: failed to load the models in the YANG library, keeping those loaded\n");
        g_mutex_unlock (&g_reload_lock);
        return true;
    }
    g_mutex_lock (&g_schema_lock);
    old = g_current;
    g_current = schema;
    g_mutex_unlock (&g_schema_lock);
    g_mutex_unlock (&g_reload_lock);
    sch_free (old);
    return true;
}

gboolean
rest_init (const char *path, bool all_models)
{
    struct sysinfo info;
    struct timespec monotime;
    struct timespec monotime_raw;

    /* Calculate boot time in seconds since the Epoch */
    sysinfo (&info);
    g_boottime = time (NULL) - info.uptime;
    /* Allow for adjusted time */
    clock_gettime(CLOCK_MONOTONIC, &monotime);
    clock_gettime(CLOCK_MONOTONIC_RAW, &monotime_raw);
    g_boottime += (monotime.tv_sec - monotime_raw.tv_sec);

    /* Load Data Models, and load them again when the YANG library changes */
    g_models_path = g_strdup (path);
    g_all_models = all_models;
    if (!all_models)
        apteryx_watch (SCH_YANG_LIBRARY_CONTENT_ID, yang_library_changed);
    g_mutex_lock (&g_reload_lock);
    g_current = schema_load ();
    g_mutex_unlock (&g_reload_lock);
    if (!g_current)
    {
        if (!all_models)
            apteryx_unwatch (SCH_YANG_LIBRARY_CONTENT_ID, yang_library_changed);
        return false;
    }

    restconf_monitoring_create (g_current);

    /* Register with the YANG condition parser */
    sch_condition_register (debug, verbose);


    return true;
}

void
rest_shutdown (void)
{
    rest_bindings_shutdown ();
    if (!g_all_models)
        apteryx_unwatch (SCH_YANG_LIBRARY_CONTENT_ID, yang_library_changed);
    /* Cleanup datamodels */
    if (g_current)
        sch_free (g_current);
    g_current = NULL;
    g_free (g_models_path);
    g_free (g_content_id);
}
