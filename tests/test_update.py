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


def test_restconf_update_variable_with_key_value():
    """
    PATCHing a variable by specifying the variable in the URI and in the data
    should not cause a crash. Whether or not it should actually work is another
    issue. At the moment, it does return a status code 204, but doesn't set the
    variable as might be hoped.
    """
    data = '{"animal":{"name":"wombat","type":"big"}}'
    response = requests.post(f"{server_uri}{docroot}/data/test/animals", auth=server_auth, data=data, headers=set_restconf_headers)
    data = '{"claws":"4"}'
    response = requests.patch(f"{server_uri}{docroot}/data/test/animals/animal=wombat/claws", auth=server_auth, data=data, headers=set_restconf_headers)
    assert response.status_code == 204
