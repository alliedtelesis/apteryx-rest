import apteryx
import requests
from conftest import server_uri, server_auth, docroot, get_restconf_headers


def setup_function():
    apteryx.prune("/t5")


def teardown_function():
    apteryx.prune("/t5")


def test_binding_body_object():
    response = requests.post("{}{}/test5/users".format(server_uri, docroot), auth=server_auth, data='{"name": "bob", "age": 30}')
    assert response.status_code == 204
    assert apteryx.get("/t5/users/bob") == "30"


def test_binding_body_field():
    response = requests.put("{}{}/test5/users/bob/age".format(server_uri, docroot), auth=server_auth, data='31')
    assert response.status_code == 204
    assert apteryx.get("/t5/users/bob") == "31"


def test_binding_path():
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/test5/users/bob".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() == {"name": "bob", "age": "30", "method": "GET"}


def test_binding_path_decoded():
    apteryx.set("/t5/users/b ob", "30")
    response = requests.get("{}{}/test5/users/b%20ob".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json()["name"] == "b ob"


def test_binding_query():
    response = requests.post("{}{}/test5/users?age=40".format(server_uri, docroot), auth=server_auth, data='{"name": "carol"}')
    assert response.status_code == 204
    assert apteryx.get("/t5/users/carol") == "40"
    # The body wins
    response = requests.post("{}{}/test5/users?age=1".format(server_uri, docroot), auth=server_auth, data='{"name": "dave", "age": 2}')
    assert response.status_code == 204
    assert apteryx.get("/t5/users/dave") == "2"


def test_binding_most_literal():
    apteryx.set("/t5/users/me", "30")
    response = requests.get("{}{}/test5/users/me".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 404
    assert response.json() == {"code": "not-found"}


def test_binding_status():
    apteryx.set("/t5/users/bob", "30")
    response = requests.post("{}{}/test5/users".format(server_uri, docroot), auth=server_auth, data='{"name": "bob", "age": 30}')
    assert response.status_code == 409
    assert response.json() == {"code": "exists", "message": "user exists"}


def test_binding_invalid_input():
    response = requests.post("{}{}/test5/users".format(server_uri, docroot), auth=server_auth, data='{"name": "bob", "age": 300}')
    assert response.status_code == 400
    response = requests.post("{}{}/test5/users".format(server_uri, docroot), auth=server_auth, data='{"name": ')
    assert response.status_code == 400
    assert apteryx.get("/t5/users/bob") is None


def test_binding_unbound():
    apteryx.set("/t5/users/bob", "30")
    response = requests.delete("{}{}/test5/users/bob".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 404
    assert apteryx.get("/t5/users/bob") == "30"


def test_binding_not_restconf():
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/test5/users/bob".format(server_uri, docroot), auth=server_auth, headers=get_restconf_headers)
    assert response.status_code == 404


def test_binding_keeps_method():
    # The handler sees the request's method; over RESTCONF it is POST
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/test5/users/bob".format(server_uri, docroot), auth=server_auth)
    assert response.json()["method"] == "GET"
    data = '{"input": {"name": "bob"}}'
    response = requests.post("{}{}/operations/testing-5:get-user".format(server_uri, docroot), auth=server_auth,
                             headers={"Content-Type": "application/yang-data+json", "Accept": "application/yang-data+json"}, data=data)
    assert response.json()["testing-5:output"]["method"] == "POST"


def test_binding_action():
    # {name} fills the action's path; the body is its age input
    apteryx.set("/t5:test/people/fred/name", "fred")
    response = requests.post("{}{}/test5/people/fred/age".format(server_uri, docroot), auth=server_auth, data='74')
    assert response.status_code == 204
    assert apteryx.get("/t5:test/people/fred/age") == "74"
    apteryx.prune("/t5:test/people/fred")


def test_binding_invalid_ignored():
    # A binding whose keys are not in its URL is not registered
    response = requests.get("{}{}/test5/bad/x".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 404


def test_binding_path_leaf_list():
    # A URL value for a leaf-list is its one entry
    response = requests.put("{}{}/test5/users/bob/tag".format(server_uri, docroot), auth=server_auth, data='"red"')
    assert response.status_code == 204
    assert apteryx.get("/t5/tags/bob") == "red"


def test_binding_body_leaf_list():
    data = '{"names": ["bob", "carol"], "tag": "blue"}'
    response = requests.post("{}{}/test5/tags".format(server_uri, docroot), auth=server_auth, data=data)
    assert response.status_code == 204
    assert apteryx.get("/t5/tags/bob") == "blue"
    assert apteryx.get("/t5/tags/carol") == "blue"


def test_binding_query_leaf_list():
    # Each value of a repeated query field is an entry
    response = requests.post("{}{}/test5/tags?names=bob&names=carol".format(server_uri, docroot), auth=server_auth,
                             data='{"tag": "green"}')
    assert response.status_code == 204
    assert apteryx.get("/t5/tags/bob") == "green"
    assert apteryx.get("/t5/tags/carol") == "green"


def test_binding_query_leaf_list_body_wins():
    response = requests.post("{}{}/test5/tags?names=carol".format(server_uri, docroot), auth=server_auth,
                             data='{"names": ["bob"], "tag": "green"}')
    assert response.status_code == 204
    assert apteryx.get("/t5/tags/bob") == "green"
    assert apteryx.get("/t5/tags/carol") is None


def test_binding_query_repeated_leaf():
    # The first value of a repeated query field that is not a leaf-list counts
    response = requests.post("{}{}/test5/users?age=40&age=50".format(server_uri, docroot), auth=server_auth,
                             data='{"name": "carol"}')
    assert response.status_code == 204
    assert apteryx.get("/t5/users/carol") == "40"


def test_binding_leaf_list_invalid():
    # Each entry is validated
    response = requests.put("{}{}/test5/users/B0B/tag".format(server_uri, docroot), auth=server_auth, data='"red"')
    assert response.status_code == 400
    response = requests.post("{}{}/test5/tags?names=bob&names=B0B".format(server_uri, docroot), auth=server_auth,
                             data='{"tag": "red"}')
    assert response.status_code == 400
    assert apteryx.get("/t5/tags/bob") is None


def test_binding_output():
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/test5/users/bob/age".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() == "30"


def test_binding_output_list():
    apteryx.set("/t5/users/bob", "30")
    apteryx.set("/t5/tags/bob", "admin")
    response = requests.get("{}{}/test5/users/bob/tags".format(server_uri, docroot), auth=server_auth,
                            headers={"X-JSON-Array": "on"})
    assert response.status_code == 200
    assert response.json() == ["admin"]


def test_binding_output_absent():
    # An absent list is an empty one, and any other absent field null
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/test5/users/bob/tags".format(server_uri, docroot), auth=server_auth,
                            headers={"X-JSON-Array": "on"})
    assert response.status_code == 200
    assert response.json() == []
    response = requests.get("{}{}/test5/users/bob/tags".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() == {}
    response = requests.get("{}{}/test5/users/bob/message".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() is None


def test_binding_output_error():
    # A failure is the handler's error output, not the field
    response = requests.get("{}{}/test5/users/nobody/age".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 404
    assert response.json() == {"code": "not-found"}


def test_binding_empty_output():
    # With output, a binding always answers with a body (the output is "*")
    response = requests.get("{}{}/test5/tags/all".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() == {}
    response = requests.get("{}{}/test5/tags".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() == {}
    response = requests.get("{}{}/test5/tags".format(server_uri, docroot), auth=server_auth,
                            headers={"X-JSON-Array": "on"})
    assert response.status_code == 200
    assert response.json() == []
    apteryx.set("/t5/tags/bob", "admin")
    response = requests.get("{}{}/test5/tags".format(server_uri, docroot), auth=server_auth,
                            headers={"X-JSON-Array": "on"})
    assert response.json() == ["admin"]


def test_binding_method_not_on_rpc_path():
    # A binding's method is only for its URL: add-user's PUT and get-user's GET bindings do not
    # let PUT or GET call them at their own path
    headers = {"X-JSON-Namespace": "on"}
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/operations/testing-5:get-user".format(server_uri, docroot), auth=server_auth, headers=headers)
    assert response.status_code == 405
    response = requests.put("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=headers,
                            data='{"name": "ann", "age": 5}')
    assert response.status_code == 405
    assert apteryx.get("/t5/users/ann") is None
    # Nor over RESTCONF, which only POSTs RPCs anyway
    response = requests.get("{}{}/operations/testing-5:get-user".format(server_uri, docroot), auth=server_auth,
                            headers=get_restconf_headers)
    assert response.status_code == 405


def test_binding_duplicate_ignored():
    # GET /test5/users/{names} is tag-users' too, but get-user's was first: tag-users' is not added
    apteryx.set("/t5/users/bob", "30")
    response = requests.get("{}{}/test5/users/bob".format(server_uri, docroot), auth=server_auth)
    assert response.status_code == 200
    assert response.json() == {"name": "bob", "age": "30", "method": "GET"}
    assert apteryx.get("/t5/tags/bob") is None


def test_binding_invalid_body_message():
    response = requests.post("{}{}/test5/users".format(server_uri, docroot), auth=server_auth, data='{"name": ')
    assert response.status_code == 400
    assert response.headers["Content-Type"] == "application/json"
    assert response.json()["message"].startswith("Invalid JSON: ")
    response = requests.post("{}{}/test5/users".format(server_uri, docroot), auth=server_auth, data='[1]')
    assert response.status_code == 400
    assert response.json() == {"message": "Invalid JSON: an object was expected"}
    assert apteryx.get("/t5/users/bob") is None
