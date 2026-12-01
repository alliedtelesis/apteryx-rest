import apteryx
import json
import requests
from conftest import server_uri, server_auth, docroot, get_restconf_headers, set_restconf_headers

# /test/hops is a list without a key: its entries are keyed by their position


def test_restconf_keyless_list_put_keeps_order():
    hops = [{"type": "ip", "address": "192.0.2.%d" % i} for i in range(12)]
    hops[3]["metric"] = 7
    response = requests.put("{}{}/data/test/hops".format(server_uri, docroot), auth=server_auth,
                            data=json.dumps({"hops": hops}), headers=set_restconf_headers)
    assert response.status_code == 201 or response.status_code == 204
    # Every entry is kept (they all have the same first leaf), keyed by its position
    for i in range(12):
        assert apteryx.get("/test/hops/%d/address" % i) == "192.0.2.%d" % i
    assert apteryx.get("/test/hops/3/metric") == "7"
    # And given back in order: 10 and 11 are not before 2
    response = requests.get("{}{}/data/test/hops".format(server_uri, docroot), auth=server_auth, headers=get_restconf_headers)
    assert response.status_code == 200
    assert response.json() == {"hops": hops}


def test_restconf_keyless_list_get_with_defaults():
    # Entries a daemon keyed by position, one of them without the first leaf
    for i in range(12):
        apteryx.set("/test/hops/%d/address" % i, "192.0.2.%d" % i)
        if i != 4:
            apteryx.set("/test/hops/%d/type" % i, "ip")
    apteryx.set("/test/hops/3/metric", "7")
    expected = [{"address": "192.0.2.%d" % i, "metric": 7 if i == 3 else 5} for i in range(12)]
    for i in range(12):
        if i != 4:
            expected[i]["type"] = "ip"
    for path in ("test/hops", "test"):
        response = requests.get("{}{}/data/{}?with-defaults=report-all".format(server_uri, docroot, path),
                                auth=server_auth, headers=get_restconf_headers)
        assert response.status_code == 200
        hops = response.json()["hops"] if path == "test/hops" else response.json()["test"]["hops"]
        assert hops == expected
