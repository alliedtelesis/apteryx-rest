import apteryx
import os
import pytest
import requests
import shutil
import signal
import subprocess
import tempfile
import time
from conftest import server_uri, server_auth, docroot, get_restconf_headers
from fcgi import fcgi_request

# apteryx-rest loads the models the YANG library (/yang-library) lists, and
# loads them again when it changes; with no YANG library it loads none, and
# with --all-models every model, whatever the YANG library lists.

BUILD = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".build"))
REST = os.path.abspath(os.path.join(BUILD, "..", "apteryx-rest"))
TOOL = os.path.join(BUILD, "usr", "bin", "apteryx-yang-library")
APTERYXD = os.path.join(BUILD, "usr", "bin", "apteryxd")
APTERYX = os.path.join(BUILD, "usr", "bin", "apteryx")
MODELS = os.path.join(BUILD, "etc", "restconf") + "/"
RPC = os.path.join(BUILD, "usr", "share", "restconf") + "/"
# The features run.sh writes the YANG library with (and not "magic")
DEFAULT_FEATURES = ["dummy", "test-time", "ether", "fast"]


def write_yang_library(*args, env=None):
    subprocess.run([TOOL, "-m", MODELS] + list(args), env=env, check=True, stdout=subprocess.DEVNULL)


def wait_for(check, timeout=5):
    end = time.time() + timeout
    while time.time() < end:
        if check():
            return True
        time.sleep(0.1)
    return check()


def status(path):
    return requests.get("{}{}/data{}".format(server_uri, docroot, path), auth=server_auth, headers=get_restconf_headers).status_code


def default_loaded():
    return (status("/test/settings/testtime") == 200 and status("/test/settings/magictime") != 200 and
            status("/t2:test/settings/priority") == 200)


@pytest.fixture
def yang_library():
    """Change the YANG library of the shared apteryx-rest, and write run.sh's
    back afterwards, waiting for apteryx-rest to load it."""
    apteryx.set("/test/settings/testtime/days", "1")
    apteryx.set("/test/settings/magictime/days", "1")
    yield write_yang_library
    write_yang_library(*DEFAULT_FEATURES)
    assert wait_for(default_loaded)
    apteryx.prune("/test/settings/testtime")
    apteryx.prune("/test/settings/magictime")


def test_yang_library_reload_feature_disabled(yang_library):
    assert default_loaded()
    yang_library("dummy", "ether", "fast")
    assert wait_for(lambda: status("/test/settings/testtime") != 200)
    assert status("/test/settings/priority") == 200


def test_yang_library_reload_feature_enabled(yang_library):
    assert status("/test/settings/magictime") != 200
    yang_library(*(DEFAULT_FEATURES + ["magic"]))
    assert wait_for(lambda: status("/test/settings/magictime") == 200)
    assert status("/test/settings/testtime") == 200


def test_yang_library_reload_model_left_out(yang_library):
    assert status("/t2:test/settings/priority") == 200
    yang_library("-x", "testing-2", *DEFAULT_FEATURES)
    assert wait_for(lambda: status("/t2:test/settings/priority") != 200)
    assert status("/test/settings/priority") == 200


def test_yang_library_removed_keeps_models(yang_library):
    apteryx.prune("/yang-library")
    time.sleep(1)
    assert default_loaded()
    assert status("/test/settings/priority") == 200


class PrivateRest:
    """apteryx-rest, with its own apteryxd (so with its own YANG library), on
    its own FastCGI socket."""

    def __init__(self, *args):
        self.dir = tempfile.mkdtemp(prefix="rest-yl-")
        self.sock = os.path.join(self.dir, "rest.sock")
        self.env = dict(os.environ, APTERYX_PATH=self.dir, LUA_CPATH=os.path.join(BUILD, "usr", "lib", "lib?.so") + ";;")
        subprocess.run([APTERYXD, "-b", "-p", os.path.join(self.dir, "apteryxd.pid")], env=self.env, check=True)
        assert wait_for(lambda: os.path.exists(os.path.join(self.dir, "apteryxd.pid")))
        subprocess.run([REST, "-b", "-m", MODELS, "-r", RPC, "-p", os.path.join(self.dir, "rest.pid"), "-s", self.sock] + list(args),
                       env=self.env, check=True)
        assert wait_for(lambda: os.path.exists(self.sock))

    def set(self, path, value):
        subprocess.run([APTERYX, "-s", path, value], env=self.env, check=True, stdout=subprocess.DEVNULL)

    def get(self, path):
        return subprocess.run([APTERYX, "-g", path], env=self.env, capture_output=True, text=True).stdout.strip()

    def status(self, path):
        return fcgi_request(self.sock, "GET", docroot, "/data" + path, content_type="")[0]

    def stop(self):
        for name in ["rest.pid", "apteryxd.pid"]:
            pidfile = os.path.join(self.dir, name)
            try:
                with open(pidfile) as f:
                    pid = int(f.read())
                os.kill(pid, signal.SIGTERM)
                wait_for(lambda: not os.path.exists("/proc/%d" % pid) or open("/proc/%d/stat" % pid).read().split()[2] == "Z")
            except (OSError, ValueError):
                pass
        shutil.rmtree(self.dir, ignore_errors=True)


@pytest.fixture
def private_rest():
    servers = []

    def start(*args):
        servers.append(PrivateRest(*args))
        return servers[-1]
    yield start
    for server in servers:
        server.stop()


def test_yang_library_start_without(private_rest):
    rest = private_rest()
    rest.set("/test/settings/priority", "1")
    rest.set("/test/settings/testtime/days", "1")
    rest.set("/test/settings/magictime/days", "1")
    rest.set("/test3/state/age", "1")
    # No YANG library: no models, only what is in no model
    assert rest.status("/test/settings/priority") != 200
    assert rest.status("/test3/state/age") == 200
    # The YANG library written: the models it lists, with their features
    write_yang_library(*DEFAULT_FEATURES, env=rest.env)
    assert wait_for(lambda: rest.status("/test/settings/priority") == 200)
    assert rest.status("/test/settings/testtime") == 200
    assert rest.status("/test/settings/magictime") != 200


def test_yang_library_all_models(private_rest):
    rest = private_rest("--all-models")
    rest.set("/test/settings/priority", "1")
    rest.set("/test/settings/testtime/days", "1")
    rest.set("/test/settings/magictime/days", "1")
    # Every model with every feature, with no YANG library (and none written)
    assert rest.status("/test/settings/priority") == 200
    assert rest.status("/test/settings/testtime") == 200
    assert rest.status("/test/settings/magictime") == 200
    assert rest.get("/yang-library/content-id") in ("", "Not found")
    # What the YANG library lists makes no difference
    write_yang_library("dummy", env=rest.env)
    time.sleep(1)
    assert rest.status("/test/settings/testtime") == 200
    assert rest.status("/test/settings/magictime") == 200
