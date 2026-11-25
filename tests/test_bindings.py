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
