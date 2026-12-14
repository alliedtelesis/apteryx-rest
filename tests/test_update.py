import apteryx
import json
import pytest
import requests
from conftest import server_uri, server_auth, docroot, set_restconf_headers, rfc3986_reserved

# The test_restconf_update_legacy_* tests send the contents of the target as
# the PATCH body. RFC 8040 4.6.1 has the body be the target itself, as for PUT,
# so these are not RFC 8040 requests: they are kept so that clients written
# for the contents still work.


def test_restconf_update_legacy_string():
    apteryx.set("/test/settings/description", "previously set")
    data = """{"description": "this is a description"}"""
    response = requests.patch("{}{}/data/test/settings".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/test/settings/description") == "this is a description"


def test_restconf_update_legacy_missing_string():
    apteryx.set("/test/settings/description", "")
    data = """{"description": "this is a description"}"""
    response = requests.patch("{}{}/data/test/settings".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/test/settings/description") == "this is a description"


def test_restconf_update_legacy_existing_list_entry():
    tree = """
{
    "animal" : [
        {
            "name": "cat",
            "colour": "purple"
        }
    ]
}
"""
    response = requests.patch("{}{}/data/test/animals".format(server_uri, docroot), auth=server_auth, data=tree, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/cat/name") == "cat"
    assert apteryx.get("/test/animals/animal/cat/colour") == "purple"
    assert apteryx.get("/test/animals/animal/cat/type") == "1"


def test_restconf_update_legacy_new_list_entry():
    # A PATCH may create a child of its target (RFC 8040 4.6.1)
    tree = """
{
    "animal" : [
        {
            "name": "frog",
            "type": "little"
        }
    ]
}
"""
    response = requests.patch("{}{}/data/test/animals".format(server_uri, docroot), auth=server_auth, data=tree, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/frog/name") == "frog"
    assert apteryx.get("/test/animals/animal/frog/type") == "2"


def test_restconf_update_legacy_existing_list_key():
    data = '{"name" : "fox"}'
    response = requests.patch("{}{}/data/test/animals/animal=cat".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 405


def test_restconf_update_legacy_existing_list_2key():
    apteryx.set("/test/friends/fred_73/name", "fred")
    apteryx.set("/test/friends/fred_73/age", "73")
    data = '{"name" : "barney"}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 405
    data = '{"age" : 65}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 405
    data = '{"name" : "fred", "age" : 65}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 405
    data = '{"name" : "barney", "age" : 73}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 405
    data = '{"name" : "barney", "age" : 65}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 405
    data = '{"name" : "fred", "age" : 73}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/friends/fred_73/name") == "fred"
    assert apteryx.get("/test/friends/fred_73/age") == "73"


def test_restconf_update_legacy_existing_list_non_key():
    data = '{"colour" : "pink"}'
    response = requests.patch("{}{}/data/test/animals/animal=cat".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204


def test_restconf_update_legacy_list_non_key_by_key_with_reserved_characters():
    for c in rfc3986_reserved:
        apteryx.prune("/test/settings/users")
        name = f"fred{c}jones"
        encoded = f"fred%{ord(c):02X}jones"
        key = name if c != '/' else encoded
        apteryx.set(f"/test/settings/users/{key}/name", name)
        apteryx.set(f"/test/settings/users/{key}/age", "33")
        data = json.dumps({"age": 74})
        response = requests.patch(f"{server_uri}{docroot}/data/test/settings/users={encoded}", auth=server_auth, data=data, headers=set_restconf_headers)
        message = f"Failed to process reserved character '{name}'"
        assert response.status_code == 204, message
        assert len(response.content) == 0, message
        print(apteryx.get_tree("/test/settings/users"))
        assert apteryx.get(f"/test/settings/users/{key}/age") == "74", message


def test_restconf_update_legacy_leaf():
    # The value of the leaf alone
    apteryx.set("/test/animals/animal/wombat/name", "wombat")
    apteryx.set("/test/animals/animal/wombat/claws", "5")
    data = '"3"'
    response = requests.patch(f"{server_uri}{docroot}/data/test/animals/animal=wombat/claws", auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/wombat/claws") == "3"


@pytest.mark.parametrize("url, data, path, value", [
    ("/data/test/animals/animal=frog", '{"colour": "pink"}', "/test/animals/animal/frog/colour", "pink"),
    ("/data/test/animals/animal=cat/colour", '"pink"', "/test/animals/animal/cat/colour", "pink"),
])
def test_restconf_update_legacy_missing_target(url, data, path, value):
    # The contents of a target that is missing create it, unlike an RFC 8040 PATCH
    response = requests.patch(f"{server_uri}{docroot}{url}", auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get(path) == value


def test_restconf_update_legacy_child_named_as_target():
    # The target testing-5:test/notes has a child leaf notes: a body with just
    # a notes member is that child, not the target
    try:
        apteryx.set("/t5:test/notes/author", "fred")
        data = '{"notes": "hello"}'
        response = requests.patch(f"{server_uri}{docroot}/data/testing-5:test/notes", auth=server_auth, data=data, headers=set_restconf_headers)
        assert response.status_code == 204
        assert apteryx.get("/t5:test/notes/notes") == "hello"
        assert apteryx.get("/t5:test/notes/author") == "fred"
    finally:
        apteryx.prune("/t5:test/notes")


def test_restconf_update_rfc_leaf():
    # The body is the leaf, as for PUT (RFC 8040 4.6.1)
    apteryx.set("/test/animals/animal/wombat/name", "wombat")
    apteryx.set("/test/animals/animal/wombat/claws", "5")
    data = '{"claws":"4"}'
    response = requests.patch(f"{server_uri}{docroot}/data/test/animals/animal=wombat/claws", auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/wombat/claws") == "4"
    data = '{"testing:claws":"2"}'
    response = requests.patch(f"{server_uri}{docroot}/data/test/animals/animal=wombat/claws", auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/wombat/claws") == "2"


def test_restconf_update_rfc_leaf_not_the_leaf():
    # An object for a leaf that is not the leaf is refused, not set to nothing
    for data in ['{"colour":"4"}', '{"other:claws":"4"}', '{}', '{"claws":"4","colour":"red"}']:
        apteryx.set("/test/animals/animal/wombat/name", "wombat")
        apteryx.set("/test/animals/animal/wombat/claws", "5")
        response = requests.patch(f"{server_uri}{docroot}/data/test/animals/animal=wombat/claws", auth=server_auth, data=data, headers=set_restconf_headers)
        assert response.status_code == 400, data
        assert apteryx.get("/test/animals/animal/wombat/claws") == "5", data


def test_restconf_update_rfc_container():
    # The body is the target, by name or module:name (RFC 8040 4.6.1, RFC 7951 4)
    data = '{"settings": {"description": "this is a description"}}'
    response = requests.patch("{}{}/data/test/settings".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/test/settings/description") == "this is a description"
    assert apteryx.get("/test/settings/priority") == "1"
    data = '{"testing:settings": {"priority": 3}}'
    response = requests.patch("{}{}/data/test/settings".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert apteryx.get("/test/settings/description") == "this is a description"
    assert apteryx.get("/test/settings/priority") == "3"


def test_restconf_update_rfc_container_not_object():
    data = '{"settings": "this is a description"}'
    response = requests.patch("{}{}/data/test/settings".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 400
    assert response.json()["ietf-restconf:errors"]["error"][0]["error-tag"] == "invalid-value"


def test_restconf_update_rfc_other_module():
    # Another module's name is not the target, so is read as a child, which there is not
    data = '{"testing-2:settings": {"description": "this is a description"}}'
    response = requests.patch("{}{}/data/test/settings".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 404
    assert apteryx.get("/test/settings/description") is None


def test_restconf_update_rfc_augmented_leaf():
    data = '{"testing2-augmented:speed": 99}'
    response = requests.patch("{}{}/data/testing-2:test/settings/testing2-augmented:speed".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/t2:test/settings/speed") == "99"
    data = '{"testing-2:speed": 98}'
    response = requests.patch("{}{}/data/testing-2:test/settings/testing2-augmented:speed".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 400
    assert apteryx.get("/t2:test/settings/speed") == "99"


def test_restconf_update_rfc_new_list_entry():
    data = '{"testing:animals": {"animal": [{"name": "frog", "type": "little"}]}}'
    response = requests.patch("{}{}/data/test/animals".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/frog/type") == "2"
    assert apteryx.get("/test/animals/animal/cat/type") == "1"


def test_restconf_update_rfc_list_entry():
    data = '{"animal": [{"name": "cat", "colour": "pink"}]}'
    response = requests.patch("{}{}/data/test/animals/animal=cat".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/cat/colour") == "pink"
    assert apteryx.get("/test/animals/animal/cat/type") == "1"


def test_restconf_update_rfc_list_entry_without_key():
    # The key is in the URI, so may be left out of the body
    data = '{"testing:animal": [{"colour": "pink"}]}'
    response = requests.patch("{}{}/data/test/animals/animal=cat".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/cat/name") == "cat"
    assert apteryx.get("/test/animals/animal/cat/colour") == "pink"


def test_restconf_update_rfc_list_entry_2key():
    apteryx.set("/test/friends/fred_73/name", "fred")
    apteryx.set("/test/friends/fred_73/age", "73")
    data = '{"friends": [{"name": "fred", "age": 73, "alive": true}]}'
    response = requests.patch("{}{}/data/test/friends=fred,73".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/friends/fred_73/alive") == "true"


def test_restconf_update_rfc_list_key():
    # The keys in the body must be those in the URI (RFC 8040 4.6.1)
    apteryx.set("/test/friends/fred_73/name", "fred")
    apteryx.set("/test/friends/fred_73/age", "73")
    for url, data in [("/data/test/animals/animal=cat", '{"animal": [{"name": "fox", "colour": "pink"}]}'),
                      ("/data/test/friends=fred,73", '{"friends": [{"name": "fred", "age": 65}]}'),
                      ("/data/test/friends=fred,73", '{"friends": [{"name": "barney", "age": 73}]}')]:
        response = requests.patch(f"{server_uri}{docroot}{url}", auth=server_auth, data=data, headers=set_restconf_headers)
        assert response.status_code == 405, data
    assert apteryx.get_tree("/test/animals/animal/fox") == {}
    assert apteryx.get("/test/friends/fred_73/age") == "73"
    assert apteryx.get("/test/friends/fred_73/name") == "fred"


def test_restconf_update_rfc_list_entry_not_one_entry():
    for data in ['{"animal": {"name": "cat", "colour": "pink"}}',
                 '{"animal": [{"name": "cat"}, {"name": "dog"}]}',
                 '{"animal": []}',
                 '{"animal": ["cat"]}']:
        response = requests.patch("{}{}/data/test/animals/animal=cat".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
        assert response.status_code == 400, data
        assert response.json()["ietf-restconf:errors"]["error"][0]["error-tag"] == "invalid-value"
        assert apteryx.get("/test/animals/animal/cat/colour") is None


@pytest.mark.parametrize("url, data, path", [
    ("/data/test/animals/animal=frog", '{"animal": [{"name": "frog", "colour": "pink"}]}', "/test/animals/animal/frog"),
    ("/data/test/animals/animal=frog/colour", '{"colour": "pink"}', "/test/animals/animal/frog"),
    ("/data/test/animals/animal=frog/toys", '{"toys": {"toy": ["ball"]}}', "/test/animals/animal/frog"),
    ("/data/test/animals/animal=cat/colour", '{"colour": "pink"}', "/test/animals/animal/cat/colour"),
    ("/data/test/friends=fred,74", '{"friends": [{"name": "fred", "age": 74}]}', "/test/friends/fred_74"),
])
def test_restconf_update_rfc_missing_target(url, data, path):
    # A PATCH must not create its target (RFC 8040 4.6)
    response = requests.patch(f"{server_uri}{docroot}{url}", auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 404
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "invalid-value",
            "error-message" : "uri path not found"
        }
        ]
    }
}
    """)
    assert apteryx.get(path) is None
    assert apteryx.get_tree(path) == {}


def test_restconf_update_rfc_container_in_list_entry():
    data = '{"toys": {"toy": ["ball"]}}'
    response = requests.patch("{}{}/data/test/animals/animal=parrot/toys".format(server_uri, docroot), auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
    assert apteryx.get("/test/animals/animal/parrot/toys/toy/ball") == "ball"
    assert apteryx.get("/test/animals/animal/parrot/toys/toy/rings") == "rings"


def test_restconf_update_rfc_target_named_as_child():
    # The target testing-5:test/notes has a child leaf notes: by module:name
    # the body is the target (a bare notes is the child, as in
    # test_restconf_update_legacy_child_named_as_target)
    try:
        apteryx.set("/t5:test/notes/author", "fred")
        data = '{"testing-5:notes": {"notes": "hello", "author": "barney"}}'
        response = requests.patch(f"{server_uri}{docroot}/data/testing-5:test/notes", auth=server_auth, data=data, headers=set_restconf_headers)
        assert response.status_code == 204
        assert apteryx.get("/t5:test/notes/notes") == "hello"
        assert apteryx.get("/t5:test/notes/author") == "barney"
    finally:
        apteryx.prune("/t5:test/notes")
