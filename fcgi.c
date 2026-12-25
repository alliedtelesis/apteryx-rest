/**
 * @file fcgi.c
 * FastCGI handler for Apteryx-rest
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
#include <sys/socket.h>
#include <poll.h>
#include <errno.h>
#undef PACKAGE
#undef PACKAGE_NAME
#undef PACKAGE_STRING
#undef PACKAGE_TARNAME
#undef PACKAGE_VERSION
#undef VERSION
#include <fcgi_config.h>
#include <fcgiapp.h>

#define UNKNOWN_STR "unknown"

/* Largest request body we will accept, in bytes. */
#define REST_MAX_CONTENT_LENGTH (16 * 1024 * 1024)

static req_callback g_cb;
static const char *g_socket = NULL;
static int g_sock = -1;
static GThread *g_thread = NULL;
static bool g_running = false;
static bool g_stopping = false;

static void
dump_request (FCGX_Request * r)
{
    char **envp = r->envp;
    VERBOSE ("FCGI_PARAMS:\n");
    while (envp && *envp) {
        VERBOSE ("%s\n", *envp);
        envp++;
    }
    return;
}

static int
get_flags (FCGX_Request * r)
{
    int flags = 0;
    char *param;

    /* Method */
    param = FCGX_GetParam ("REQUEST_METHOD", r->envp);
    if (g_strcmp0 (param, "GET") == 0)
        flags |= FLAGS_METHOD_GET;
    else if (g_strcmp0 (param, "POST") == 0)
        flags |= FLAGS_METHOD_POST;
    else if (g_strcmp0 (param, "PUT") == 0)
        flags |= FLAGS_METHOD_PUT;
    else if (g_strcmp0 (param, "PATCH") == 0)
        flags |= FLAGS_METHOD_PATCH;
    else if (g_strcmp0 (param, "DELETE") == 0)
        flags |= FLAGS_METHOD_DELETE;
    else if (g_strcmp0 (param, "HEAD") == 0)
        flags |= FLAGS_METHOD_HEAD;
    else if (g_strcmp0 (param, "OPTIONS") == 0)
        flags |= FLAGS_METHOD_OPTIONS;
    else
    {
        ERROR ("Method \"%s\" not allowed\n", param);
        return -405;
    }

    /* Parse content type */
    param = FCGX_GetParam ("HTTP_CONTENT_TYPE", r->envp);
    if (!param)
        param = FCGX_GetParam ("CONTENT_TYPE", r->envp);
    if (param && strlen(param) > 0)
    {
        /* Some clients will encode raw values as text/plain,
           but we can pretend it is json encoded */
        if (g_strcmp0 (param, "application/json") == 0 ||
            g_strcmp0 (param, "text/plain") == 0)
            flags |= FLAGS_CONTENT_JSON;
        else if (g_strcmp0 (param, "application/yang-data+json") == 0)
            flags |= FLAGS_CONTENT_JSON | FLAGS_RESTCONF;
        // else if (g_strcmp0 (param, "application/xml") == 0)
        //     flags |= FLAGS_CONTENT_XML;
        // else if (g_strcmp0 (param, "application/yang.data+xml") == 0)
        //     flags |= FLAGS_CONTENT_XML | FLAGS_RESTCONF;
        else
        {
            ERROR ("Media-Type \"%s\" not allowed\n", param);
            return -415;
        }
    }
    else if (flags & (FLAGS_METHOD_POST|FLAGS_METHOD_PUT|FLAGS_METHOD_PATCH))
    {
        /* Assume default encoding */
        flags |= default_content_encoding;
    }

    /* Parse accept types */
    param = FCGX_GetParam ("HTTP_ACCEPT", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_Accept", r->envp);
    if (param)
    {
        if (g_strrstr (param, "application/json") != 0)
            flags |= FLAGS_ACCEPT_JSON;
        else if (g_strrstr (param, "application/yang-data+json") != 0)
            flags |= FLAGS_ACCEPT_JSON | FLAGS_RESTCONF;
        // if (g_strrstr (param, "application/xml") != 0)
        //     flags |= FLAGS_ACCEPT_XML;
        // if (g_strrstr (param, "application/yang-data+xml") != 0)
        //     flags |= FLAGS_ACCEPT_XML | FLAGS_RESTCONF;
        else if (g_strrstr (param, "text/event-stream") != 0)
            flags |= FLAGS_EVENT_STREAM | FLAGS_ACCEPT_JSON;
        else if (g_strrstr (param, "application/stream+json") != 0)
            flags |= FLAGS_APPLICATION_STREAM | FLAGS_ACCEPT_JSON;
        /* Any encoding - use default */
        else if (g_strrstr (param, "*/*") != 0)
            flags |= default_accept_encoding;
        else
        {
            ERROR ("Media-Type \"%s\" not allowed\n", param);
            return -406;
        }
    }

    /* JSON formatinng */
    param = FCGX_GetParam ("HTTP_X_JSON_ROOT", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_X-JSON-Root", r->envp);
    flags |= FLAGS_JSON_FORMAT_ROOT;
    if (param && strcmp (param, "off") == 0)
        flags &= ~FLAGS_JSON_FORMAT_ROOT;
    param = FCGX_GetParam ("HTTP_X_JSON_MULTI", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_X-JSON-Multi", r->envp);
    if (param && strcmp (param, "on") == 0)
        flags |= FLAGS_JSON_FORMAT_MULTI;
    /* Format lists as JSON arrays */
    if (rest_use_arrays)
        flags |= FLAGS_JSON_FORMAT_ARRAYS;
    param = FCGX_GetParam ("HTTP_X_JSON_ARRAY", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_X-JSON-Array", r->envp);
    if (flags & FLAGS_RESTCONF || (param && strcmp (param, "on") == 0))
        flags |= FLAGS_JSON_FORMAT_ARRAYS;
    if (param && strcmp (param, "off") == 0)
        flags &= ~FLAGS_JSON_FORMAT_ARRAYS;
    /* Encode values as JSON types */
    if (rest_use_types)
        flags |= FLAGS_JSON_FORMAT_TYPES;
    param = FCGX_GetParam ("HTTP_X_JSON_TYPES", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_X-JSON-Types", r->envp);
    if (flags & FLAGS_RESTCONF || (param && strcmp (param, "on") == 0))
        flags |= FLAGS_JSON_FORMAT_TYPES;
    if (param && strcmp (param, "off") == 0)
        flags &= ~FLAGS_JSON_FORMAT_TYPES;
    /* Process config only nodes */
    param = FCGX_GetParam ("HTTP_X_CONFIG_ONLY", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_X-Config-Only", r->envp);
    if (!(flags & FLAGS_RESTCONF) || (param && strcmp (param, "on") == 0))
        flags |= FLAGS_CONFIG_ONLY;
    if (param && strcmp (param, "off") == 0)
        flags &= ~FLAGS_CONFIG_ONLY;
    /* Prefix model names */
    param = FCGX_GetParam ("HTTP_X_JSON_NAMESPACE", r->envp);
    if (!param)
        param = FCGX_GetParam ("HTTP_X-JSON-Namespace", r->envp);
    if (flags & FLAGS_RESTCONF || (param && strcmp (param, "on") == 0))
        flags |= FLAGS_JSON_FORMAT_NS;
    if (param && strcmp (param, "off") == 0)
        flags &= ~FLAGS_JSON_FORMAT_NS;
    /* Always include namespace prefix if server is configured to force it */
    param = FCGX_GetParam ("REST_FORCE_NS_PREFIX", r->envp);
    if (param && strcmp (param, "on") == 0)
        flags |= FLAGS_FORCE_NS_PREFIX;
    /* Legacy appweb /api compatibility: present a single list entry keyed by its key, not as a 1-element array */
    param = FCGX_GetParam ("REST_LEGACY_KEY_AS_OBJECT", r->envp);
    if (param && strcmp (param, "on") == 0)
        flags |= FLAGS_LEGACY_KEY_AS_OBJECT;
    if (flags & FLAGS_RESTCONF)
        flags |= FLAGS_CONDITIONS | FLAGS_IDREF_VALUES;
    /* PUT flags for RESTCONF compliance */
    if (flags & FLAGS_RESTCONF)
        flags |= FLAGS_PUT_KEY_VALUE_DATA | FLAGS_PUT_REPLACE;
    return flags;
}

/* Implementation of
   https://datatracker.ietf.org/doc/html/rfc3986#section-5.2.4
   Most web servers will have already done this for us
   but it is probably faster to do again then trying to
   figure out if it is even needed.
 */
static char *
normalise_path(const char *path)
{
    GString *normalised;
    char *copy;
    char *saveptr = NULL;
    char *token;
    char *slash = NULL;

    /* The trailing-slash check below reads the last byte of "path", so an
       empty string would read path[-1]. Neither that nor a NULL path is a
       URI we can normalise. */
    if (!path || !path[0])
        return NULL;

    normalised = g_string_new(NULL);
    copy = g_strdup(path);
    token = strtok_r(copy, "/", &saveptr);
    while (token) {
        if (strcmp(token, ".") == 0) {
            /* Ignore . */
        } else if (strcmp(token, "..") == 0) {
            /* Remove the last segment, if there is one */
            slash = strrchr(normalised->str, '/');
            if (slash)
                g_string_truncate(normalised, slash - normalised->str);
        } else {
            /* Add the new segment */
            g_string_append_printf(normalised, "/%s", token);
        }
        token = strtok_r(NULL, "/", &saveptr);
    }
    free(copy);
    if (path[strlen(path) - 1] == '/')
        g_string_append_c(normalised, '/');
    return g_string_free(normalised, false);
}

static void
handle_http (void *arg, void *user_data)
{
    FCGX_Request *request = (FCGX_Request *) arg;
    (void) user_data;
    char *rpath, *uri, *path, *length, *if_match, *if_none_match, *if_modified_since, *if_unmodified_since;
    char *server_name, *server_port, *remote_addr, *remote_user;
    int flags;
    char *data = NULL;
    int len = 0;
    int rc = 0;

    DEBUG ("FCGI(%p): New connection\n", request);

    /* Debug */
    if (verbose)
    {
        dump_request (request);
    }

    /* Process the request */
    rpath = FCGX_GetParam ("DOCUMENT_ROOT", request->envp);
    if (!rpath)
        rpath = FCGX_GetParam ("DOCUMENTS", request->envp);
    uri = FCGX_GetParam ("REQUEST_URI", request->envp);
    path = uri ? normalise_path(uri) : NULL;
    if (!path)
    {
        ERROR ("Failed to parse URI path '%s'\n", uri);
        rc = 500;
        goto exit;
    }
    flags = get_flags (request);
    if (flags < 0)
    {
        rc = -(flags);
        goto exit;
    }
    server_port = FCGX_GetParam ("SERVER_PORT", request->envp);
    server_name = FCGX_GetParam ("SERVER_NAME", request->envp);
    if (server_name && g_strcmp0 (server_name, "*:80") == 0)
        server_name = NULL;
    if (!server_name)
        server_name = FCGX_GetParam ("SERVER_ADDR", request->envp);
    remote_addr = FCGX_GetParam("REMOTE_ADDR", request->envp);
    if (!remote_addr)
        remote_addr = UNKNOWN_STR;
    remote_user = FCGX_GetParam("REMOTE_USER", request->envp);
    if (!remote_user)
        remote_user = UNKNOWN_STR;
    if_match = FCGX_GetParam ("HTTP_IF_MATCH", request->envp);
    if (!if_match)
        if_match = FCGX_GetParam ("HTTP_If-Match", request->envp);
    if_none_match = FCGX_GetParam ("HTTP_IF_NONE_MATCH", request->envp);
    if (!if_none_match)
        if_none_match = FCGX_GetParam ("HTTP_If-None-Match", request->envp);
    if_modified_since = FCGX_GetParam ("HTTP_IF_MODIFIED_SINCE", request->envp);
    if (!if_modified_since)
        if_modified_since = FCGX_GetParam ("HTTP_If-Modified-Since", request->envp);
    if_unmodified_since = FCGX_GetParam ("HTTP_IF_UNMODIFIED_SINCE", request->envp);
    if (!if_unmodified_since)
        if_unmodified_since = FCGX_GetParam ("HTTP_If-Unmodified-Since", request->envp);
    length = FCGX_GetParam ("CONTENT_LENGTH", request->envp);
    if (!rpath || !path)
    {
        ERROR ("Invalid server configuration (flags:0x%x, rpath:%s, path:%s)\n",
               flags, rpath ? rpath : "(null)", path ? path : "(null)");
        rc = 500;
        goto exit;
    }
    if (length != NULL && length[0] != '\0')
    {
        char *endptr = NULL;
        long clen;

        errno = 0;
        clen = strtol (length, &endptr, 10);
        if (errno != 0 || endptr == length || *endptr != '\0' || clen < 0)
        {
            ERROR ("Invalid CONTENT_LENGTH \"%s\"\n", length);
            rc = 400;
            goto exit;
        }
        if (clen > REST_MAX_CONTENT_LENGTH)
        {
            ERROR ("CONTENT_LENGTH %ld exceeds maximum of %d\n",
                   clen, REST_MAX_CONTENT_LENGTH);
            rc = 413;
            goto exit;
        }
        len = (int) clen;
        data = calloc ((size_t) len + 1, 1);
        if (data == NULL)
        {
            ERROR ("Failed to allocate %d bytes for request body\n", len);
            rc = 500;
            goto exit;
        }
        if (len && FCGX_GetStr (data, len, request->in) != len)
        {
            ERROR ("Not enough bytes received on standard input (expected %d)\n", len);
            rc = 400;
            goto exit;
        }
    }
    g_cb ((req_handle) request, flags, rpath, path, if_match, if_none_match, if_modified_since,
           if_unmodified_since, server_name, server_port, remote_addr, remote_user, data, len);

exit:
    if (rc)
    {
        char *resp = g_strdup_printf ("Status: %d\r\n"
                                      "Content-Type: text/html\r\n\r\n"
                                      "Error. Check device log for more detail\n",
                                      rc);
        VERBOSE ("RESP:\n%s\n", resp);
        send_response (request, resp, false);
        free (resp);
    }
    free (data);
    DEBUG ("FCGI(%p): Closing connection\n", request);
    FCGX_Finish_r (request);
    g_free (request);
    free(path);
    return;
}

/* EMFILE clears when in-flight requests release their descriptors. Back off
 * between retries so that the wait does not use CPU. */
#define ACCEPT_RETRY_MIN_US     (100 * 1000)
#define ACCEPT_RETRY_MAX_US     (1000 * 1000)

/* While workers hold most descriptors, accept succeeds each time one is
 * released and then fails again. Accept also blocks until a request arrives,
 * so a long gap between failures does not show recovery. Treat the failure as
 * over only when this long passes after a successful accept without another
 * failure. */
#define ACCEPT_RECOVERY_US      (10 * G_USEC_PER_SEC)

/* Exit after failing this long so that the service manager restarts the
 * process. */
#define ACCEPT_FAIL_LIMIT_US    (60 * G_USEC_PER_SEC)

static void *
handle_fcgi (void *arg)
{
    GThreadPool *workers;
    gulong retry_delay = ACCEPT_RETRY_MIN_US;
    gint64 first_failure = 0;
    gint64 last_failure = 0;
    gint64 first_success = 0;
    unsigned int failures = 0;

    (void) arg;
    workers = g_thread_pool_new (handle_http, NULL, -1, FALSE, NULL);
    g_running = true;
    while (workers)
    {
        FCGX_Request *request = g_malloc0 (sizeof (FCGX_Request));
        FCGX_InitRequest (request, g_sock, FCGI_FAIL_ACCEPT_ON_INTR);
        /* FCGX_Accept_r can fail without setting errno. */
        errno = 0;
        int rc = FCGX_Accept_r (request);
        int err = errno;
        gint64 now = g_get_monotonic_time ();

        if (first_success && now - first_success >= ACCEPT_RECOVERY_US)
        {
            NOTICE ("FCGX_Accept_r recovered after %u failures in %" G_GINT64_FORMAT
                    " seconds\n", failures, (last_failure - first_failure) / G_USEC_PER_SEC);
            failures = 0;
            first_success = 0;
            retry_delay = ACCEPT_RETRY_MIN_US;
        }

        if (rc < 0)
        {
            g_free (request);
            if (g_stopping)
            {
                break;
            }

            first_success = 0;
            if (failures++ == 0)
            {
                first_failure = now;
                ERROR ("FCGX_Accept_r failed: rc=%d errno=%d (%s) workers=%u queued=%u\n",
                       rc, err, strerror (err), g_thread_pool_get_num_threads (workers),
                       g_thread_pool_unprocessed (workers));
            }
            last_failure = now;
            if (now - first_failure >= ACCEPT_FAIL_LIMIT_US)
            {
                ERROR ("FCGX_Accept_r failed for %" G_GINT64_FORMAT
                       " seconds, exiting for restart\n",
                       (now - first_failure) / G_USEC_PER_SEC);
                /* Worker threads may still use state that process cleanup
                 * frees, so skip the cleanup. */
                _exit (EXIT_FAILURE);
            }
            g_usleep (retry_delay);
            retry_delay = MIN (retry_delay * 2, ACCEPT_RETRY_MAX_US);
            continue;
        }

        if (failures && !first_success)
        {
            first_success = now;
        }
        g_thread_pool_push (workers, request, NULL);
    }
    DEBUG ("Stopping FCGI handler\n");
    g_running = false;
    g_thread_pool_free (workers, true, true);
    return NULL;
}

bool
fcgi_start (const char *socket, req_callback cb)
{
    DEBUG ("Starting FCGI handler on %s\n", socket);
    g_socket = socket;
    g_cb = cb;

    /* Initialise the fastcgi library */
    if (FCGX_Init () != 0)
    {
        ERROR ("FCGX_Init failed: %s\n", strerror (errno));
        return false;
    }

    /* Open the user provided socket */
    if ((g_sock = FCGX_OpenSocket (g_socket, 10)) < 0)
    {
        ERROR ("FCGX_OpenSocket failed: %s\n", strerror (errno));
        return false;
    }

    /* Create a thread to handle requests */
    if ((g_thread = g_thread_new ("fcgi handler", &handle_fcgi, NULL)) == NULL)
    {
        ERROR ("Failed to launch FCGI handler thread\n");
        return false;
    }

    return true;
}

void
send_response (req_handle handle, const char *data, bool flush)
{
    FCGX_Request *request = (FCGX_Request *) handle;
    DEBUG ("FCGI(%p): send %zu bytes\n", request, strlen (data));
    FCGX_PutS (data, request->out);
    if (flush)
        FCGX_FFlush (request->out);
}

bool
is_connected (req_handle handle, bool block)
{
    FCGX_Request *request = (FCGX_Request *) handle;
    struct pollfd pfd;
    if (!g_running)
        return false;
    pfd.fd = request->ipcFd;
    pfd.events = POLLERR | POLLHUP;
    pfd.revents = 0;
    poll (&pfd, 1, block ? -1 : 1000);
    if (pfd.revents & (POLLERR | POLLHUP))
        return false;
    return true;
}

void
fcgi_stop (void)
{
    /* The shutdown below makes accept fail. Set this first so that the
     * handler thread stops and does not retry. */
    g_stopping = true;

    /* Shutdown any pending requests */
    FCGX_ShutdownPending ();

    /* Shutdown the socket */
    if (g_sock != -1)
    {
        shutdown (g_sock, SHUT_RD);
        unlink (g_socket);
    }

    /* Wait for the thread to complete */
    g_thread_join (g_thread);
}
