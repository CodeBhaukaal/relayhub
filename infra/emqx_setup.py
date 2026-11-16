"""Idempotently configure the EXISTING EMQX broker for RelayHub.

- password auth (built-in DB, sha256+salt)
- built-in DB authorization, file source disabled, no_match=deny
- creates/updates the backend MQTT user + ACL from .env

Usage:  python -I infra/emqx_setup.py   (reads ../.env)
Never prints secrets.
"""
import base64, json, os, sys, urllib.request, urllib.error

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def load_env():
    env = {}
    for line in open(os.path.join(ROOT, ".env"), encoding="utf-8"):
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            k, v = line.split("=", 1); env[k] = v
    return env

E = load_env()
AUTH = "Basic " + base64.b64encode(f"{E['EMQX_API_KEY']}:{E['EMQX_API_SECRET']}".encode()).decode()

def api(method, path, body=None, ok=(200, 201, 204)):
    req = urllib.request.Request(E["EMQX_API_URL"] + path, method=method,
        data=json.dumps(body).encode() if body is not None else None,
        headers={"Authorization": AUTH, "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            t = r.read(); return r.status, (json.loads(t) if t else None)
    except urllib.error.HTTPError as e:
        t = e.read()
        if e.code in ok: return e.code, None
        return e.code, (json.loads(t) if t else None)

AUTHN_ID = "password_based:built_in_database"

def ensure_authn():
    s, cur = api("GET", "/authentication")
    if any(a.get("id") == AUTHN_ID for a in cur or []):
        print("authn: already enabled"); return
    s, r = api("POST", "/authentication", {
        "mechanism": "password_based", "backend": "built_in_database",
        "user_id_type": "username",
        "password_hash_algorithm": {"name": "sha256", "salt_position": "suffix"}})
    print("authn: created", s, r if s >= 300 else "")

def ensure_user(user, pw):
    s, _ = api("PUT", f"/authentication/{AUTHN_ID}/users/{user}", {"password": pw})
    if s == 404:
        s, r = api("POST", f"/authentication/{AUTHN_ID}/users", {"user_id": user, "password": pw})
    print(f"user {user}: {s}")

def ensure_authz():
    s, cur = api("GET", "/authorization/sources")
    types = [x["type"] for x in cur["sources"]]
    if "built_in_database" not in types:
        s, r = api("POST", "/authorization/sources", {"type": "built_in_database", "enable": True})
        print("authz builtin: created", s, r if s >= 300 else "")
        api("POST", "/authorization/sources/built_in_database/move", {"position": "front"})
    if "file" in types:
        src = next(x for x in cur["sources"] if x["type"] == "file")
        if src.get("enable"):
            src["enable"] = False
            s, r = api("PUT", "/authorization/sources/file", src)
            print("authz file: disabled", s, r if s >= 300 else "")
    s, r = api("PUT", "/authorization/settings", {"no_match": "deny", "deny_action": "disconnect",
        "cache": {"enable": True, "max_size": 32, "ttl": "1m"}})
    print("authz settings: no_match=deny", s, r if s >= 300 else "")

def set_rules(user, rules):
    path = f"/authorization/sources/built_in_database/rules/users/{user}"
    s, _ = api("PUT", path, {"username": user, "rules": rules})
    if s == 404:
        s, _ = api("POST", "/authorization/sources/built_in_database/rules/users", [{"username": user, "rules": rules}])
    print(f"rules {user}: {s}")

if __name__ == "__main__":
    ensure_authn()
    ensure_user(E["MQTT_USERNAME"], E["MQTT_PASSWORD"])
    ensure_authz()
    set_rules(E["MQTT_USERNAME"], [
        {"topic": "iot/v1/#", "permission": "allow", "action": "all"}])
    print("done")
