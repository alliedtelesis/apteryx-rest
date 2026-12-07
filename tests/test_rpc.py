import apteryx
import json
import requests
from conftest import server_uri, server_auth, docroot, set_restconf_headers


def test_restconf_rpc_no_input():
    apteryx.prune("/system/reboot-info")
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/system/reboot-info/reboot-time") is None
    assert apteryx.get("/system/reboot-info/message") is None
    assert apteryx.get("/system/reboot-info/language") is None


def test_restconf_rpc_empty_input():
    apteryx.prune("/system/reboot-info")
    data = ""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/system/reboot-info/reboot-time") is None
    assert apteryx.get("/system/reboot-info/message") is None
    assert apteryx.get("/system/reboot-info/language") is None


def test_restconf_rpc_with_input():
    data = """
{
    "input": {
        "delay": 2,
        "message": "Rebooting because I can"
    }
}
"""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/system/reboot-info/reboot-time") == "2"
    assert apteryx.get("/system/reboot-info/message") == "Rebooting because I can"
    assert apteryx.get("/system/reboot-info/language") is None


def test_restconf_rpc_invalid_input():
    data = """
{
    "input": {
        "delay": 2,
        "cabbage": "tastes like feet"
    }
}
"""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 404
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "invalid-value"
        }
        ]
    }
}
    """)


def test_restconf_rpc_invalid_value():
    data = """
{
    "input": {
        "delay": "notanint",
        "message": "Rebooting because I can"
    }
}
"""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 400
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "invalid-value"
        }
        ]
    }
}
    """)


def test_restconf_rpc_invalid_path():
    response = requests.post("{}{}/operations/testing-4:reboot/input/delay".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 404
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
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


def test_restconf_rpc_invalid_get_operation():
    response = requests.get("{}{}/operations/testing-4:get-reboot-info".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 405
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-not-supported",
            "error-message" : "requested operation is not supported"
        }
        ]
    }
}
    """)


def test_restconf_rpc_invalid_delete_operation():
    response = requests.delete("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 405
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-not-supported",
            "error-message" : "requested operation is not supported"
        }
        ]
    }
}
    """)


def test_restconf_rpc_invalid_get_input_node():
    response = requests.get("{}{}/operations/testing-4:reboot/delay".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 404
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "invalid-value",
            "error-message": "uri path not found"
        }
        ]
    }
}
    """)


def test_restconf_rpc_bad_handler():
    data = """
{
    "input": {
        "language": ""
    }
}
"""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 500
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-failed"
        }
        ]
    }
}
    """)


def test_restconf_rpc_fail_no_message():
    data = """
{
    "input": {
        "delay": 2,
        "language": "de"
    }
}
"""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 400
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-failed"
        }
        ]
    }
}
    """)


def test_restconf_rpc_fail_with_message():
    data = """
{
    "input": {
        "delay": 2,
        "language": "de-DE"
    }
}
"""
    response = requests.post("{}{}/operations/testing-4:reboot".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 400
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-failed",
            "error-message" : "do not support language de-DE"
        }
        ]
    }
}
    """)


def test_restconf_rpc_with_output():
    apteryx.set("/system/reboot-info/reboot-time", "2")
    apteryx.set("/system/reboot-info/message", "Rebooting because I can")
    response = requests.post("{}{}/operations/testing-4:get-reboot-info".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.status_code == 200
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "testing-4:output": {
        "reboot-time": 2,
        "message": "Rebooting because I can"
    }
}
    """)


def test_restconf_rpc_invalid_get_output_node():
    response = requests.get("{}{}/operations/testing-4:get-reboot-info/reboot-time".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 404
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "invalid-value",
            "error-message": "uri path not found"
        }
        ]
    }
}
    """)


def test_restconf_action_no_input():
    apteryx.set("/t4:test/state/age", "100")
    response = requests.post("{}{}/data/testing-4:test/state/reset".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/t4:test/state/age") is None


def test_restconf_action_empty_input():
    apteryx.set("/t4:test/state/age", "100")
    data = ""
    response = requests.post("{}{}/data/testing-4:test/state/reset".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/t4:test/state/age") is None


def test_restconf_action_with_input():
    data = """
{
    "input": {
        "delay": 55
    }
}
"""
    response = requests.post("{}{}/data/testing-4:test/state/reset".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/t4:test/state/age") == "55"


def test_restconf_action_no_input_node():
    data = """
{
    "delay": 55
}
"""
    response = requests.post("{}{}/data/testing-4:test/state/reset".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 404
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "invalid-value"
        }
        ]
    }
}
    """)


def test_restconf_action_invalid_get_operation():
    response = requests.get("{}{}/data/testing-4:test/state/get-last-reset-time".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 405
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-not-supported",
            "error-message" : "requested operation is not supported"
        }
        ]
    }
}
    """)


def test_restconf_action_invalid_delete_operation():
    response = requests.delete("{}{}/data/testing-4:test/state/reset".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 405
    assert len(response.content) > 0
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "operation-not-supported",
            "error-message" : "requested operation is not supported"
        }
        ]
    }
}
    """)


def test_restconf_action_with_output():
    apteryx.set("/t4:test/state/age", "5")
    response = requests.post("{}{}/data/testing-4:test/state/get-last-reset-time".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.status_code == 200
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "testing-4:output": {
        "last-reset": 5
    }
}
    """)


def test_restconf_rpc_list_no_input():
    response = requests.post("{}{}/data/testing-4:test/state/users=fred/set-age".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/t4:test/state/users/fred/age") is None


def test_restconf_rpc_list_with_input():
    data = """
{
    "input": {
        "age": 74
    }
}
"""
    response = requests.post("{}{}/data/testing-4:test/state/users=fred/set-age".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    assert len(response.content) == 0
    assert apteryx.get("/t4:test/state/users/fred/age") == "74"


def test_restconf_rpc_fail_with_status():
    apteryx.prune("/t5")
    data = '{"input": {"name": "bob", "age": 30}}'
    response = requests.post("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    assert response.status_code == 204
    response = requests.post("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.status_code == 409
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == json.loads("""
{
    "ietf-restconf:errors" : {
        "error" : [
        {
            "error-type" : "application",
            "error-tag" : "data-exists",
            "error-message" : "user exists",
            "error-info" : {
                "code" : "exists",
                "message" : "user exists"
            }
        }
        ]
    }
}
    """)
    apteryx.prune("/t5")


def test_restconf_rpc_fail_with_status_not_found():
    data = '{"input": {"name": "nobody"}}'
    response = requests.post("{}{}/operations/testing-5:get-user".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.status_code == 404
    error = response.json()["ietf-restconf:errors"]["error"][0]
    assert error["error-tag"] == "invalid-value"
    assert error["error-info"] == {"code": "not-found"}


def test_rpc_fail_with_status():
    # Outside RESTCONF the handler's output is the body
    apteryx.set("/t5/users/bob", "30")
    data = '{"name": "bob", "age": 30}'
    headers = {"X-JSON-Namespace": "on"}
    response = requests.post("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=headers, data=data)
    assert response.status_code == 409
    assert response.json() == {"code": "exists", "message": "user exists"}
    apteryx.prune("/t5")


def test_restconf_rpc_fail_with_output():
    # No status: 400 and operation-failed, the output is the error-info, and there is no message
    data = '{"input": {"name": "root", "age": 1}}'
    response = requests.post("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.status_code == 400
    assert response.headers["Content-Type"] == "application/yang-data+json"
    assert response.json() == {"ietf-restconf:errors": {"error": [
        {"error-type": "application", "error-tag": "operation-failed", "error-info": {"code": "reserved"}}]}}
    assert apteryx.get("/t5/users/root") is None


def test_restconf_rpc_fail_with_output_and_message():
    # A message with no status (nil)
    data = '{"input": {"name": "admin", "age": 1}}'
    response = requests.post("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=set_restconf_headers, data=data)
    print(json.dumps(response.json(), indent=4, sort_keys=True))
    assert response.status_code == 400
    assert response.json() == {"ietf-restconf:errors": {"error": [
        {"error-type": "application", "error-tag": "operation-failed", "error-message": "admin is reserved",
         "error-info": {"code": "reserved"}}]}}


def test_rpc_fail_with_output_and_message():
    # Outside RESTCONF the message is not sent: the output is the response
    data = '{"name": "admin", "age": 1}'
    headers = {"X-JSON-Namespace": "on", "X-JSON-Root": "on"}
    response = requests.post("{}{}/operations/testing-5:add-user".format(server_uri, docroot), auth=server_auth, headers=headers, data=data)
    assert response.status_code == 400
    assert response.json() == {"code": "reserved"}
