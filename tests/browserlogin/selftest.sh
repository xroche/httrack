#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Checks blserver.py with curl: every endpoint, cookie and scenario.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
python=${PYTHON:-python3}
tmp=$(mktemp -d)
pid=
cleanup() {
    if [ -n "$pid" ]; then kill "$pid" 2>/dev/null || true; fi
    rm -rf "$tmp"
}
trap cleanup EXIT

fails=0
ok() { echo "ok   $1"; }
bad() {
    echo "FAIL $1"
    fails=$((fails + 1))
}
# check DESC FILE REGEX: FILE must have a line matching REGEX.
check() { if grep -Eq -- "$3" "$2"; then ok "$1"; else bad "$1"; fi; }
# lacks DESC FILE REGEX: no line of FILE may match REGEX.
lacks() { if grep -Eq -- "$3" "$2"; then bad "$1"; else ok "$1"; fi; }
# pycheck DESC: the Python on stdin, given the scratch folder as argv[1], must pass.
pycheck() { if "$python" - "$tmp" 2>"$tmp/py.err"; then ok "$1"; else
    bad "$1"
    cat "$tmp/py.err"
fi; }
field() { "$python" -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$tmp/ready.json" "$1"; }

"$python" "$here/blserver.py" --ready-file "$tmp/ready.json" >"$tmp/stdout" &
pid=$!
# 30s, as wait_until in testlib.sh.
for _ in $(seq 300); do
    [ -s "$tmp/ready.json" ] && break
    sleep 0.1
done
[ -s "$tmp/ready.json" ] || {
    echo "FAIL server did not start"
    exit 1
}
check "ready line on stdout" "$tmp/stdout" '"https": "https://127.0.0.1:'

check "ready has the bl.localhost URL" "$tmp/ready.json" '"https_bl": "https://app.bl.localhost:[0-9]+"'

http=$(field http_localhost)
https=$(field https_localhost)
iphttp=$(field http)
blhttps=$(field https_bl)
hport=$(field http_port)
sport=$(field https_port)
cert=$(field cert)
spki=$(field spki_sha256)
c=(curl -sS --max-time 10 --cacert "$cert"
    --resolve "app.bl.localhost:$hport:127.0.0.1" --resolve "app.bl.localhost:$sport:127.0.0.1")
v='[0-9a-f]{16}'

# A wrong password shows the form again, with no cookie.
"${c[@]}" -D "$tmp/bad.h" -o "$tmp/bad.b" -d user=alice -d pass=nope "$http/login"
check "wrong password: 200" "$tmp/bad.h" '^HTTP/1.1 200'
check "wrong password: error" "$tmp/bad.b" 'LOGIN-FAILED'
for id in login user pass go; do
    check "form has id $id" "$tmp/bad.b" "id=\"$id\""
done
lacks "wrong password: no cookie" "$tmp/bad.h" '^Set-Cookie'

# Login over HTTP: no Secure cookie.
"${c[@]}" -D "$tmp/h.h" -o /dev/null -c "$tmp/h.jar" -d user=alice -d pass=secret "$http/login"
check "http login: 302" "$tmp/h.h" '^HTTP/1.1 302'
check "http login: to /protected" "$tmp/h.h" '^Location: /protected'
lacks "http login: no Secure cookie" "$tmp/h.h" '^Set-Cookie: .*Secure'

# Login over HTTPS, trusting the certificate: every cookie.
"${c[@]}" -D "$tmp/s.h" -o /dev/null -c "$tmp/s.jar" -d user=alice -d pass=secret "$https/login"
check "https login: 302" "$tmp/s.h" '^HTTP/1.1 302'
for f in h s; do
    check "$f sid HttpOnly Lax host-only" "$tmp/$f.h" '^Set-Cookie: sid=[0-9a-f]{32}; Path=/; HttpOnly; SameSite=Lax.?$'
    check "$f persist Max-Age" "$tmp/$f.h" "^Set-Cookie: persist=$v; Path=/; Max-Age=3600.?\$"
    check "$f domcookie Domain" "$tmp/$f.h" "^Set-Cookie: domcookie=$v; Path=/; Domain=localhost.?\$"
    check "$f strict" "$tmp/$f.h" "^Set-Cookie: strict=$v; Path=/; SameSite=Strict.?\$"
    check "$f jsvisible plain" "$tmp/$f.h" "^Set-Cookie: jsvisible=$v; Path=/.?\$"
done
check "https nonesecure" "$tmp/s.h" "^Set-Cookie: nonesecure=$v; Path=/; SameSite=None; Secure.?\$"
check "https secureonly" "$tmp/s.h" "^Set-Cookie: secureonly=$v; Path=/; Secure.?\$"
lacks "http nonesecure absent" "$tmp/h.h" '^Set-Cookie: (nonesecure|secureonly)='

# The public-key pin works without the CA file.
curl -sS --max-time 10 -k --pinnedpubkey "sha256//$spki" -o "$tmp/pin.b" "$https/login"
check "https with SPKI pin" "$tmp/pin.b" 'id="login"'

# The redirect wall, and a session from either scheme.
"${c[@]}" -D "$tmp/w.h" -o /dev/null "$https/protected"
check "no session: 302 to login" "$tmp/w.h" '^Location: /login\?next=/protected'
"${c[@]}" -o "$tmp/p.b" -b "$tmp/h.jar" "$https/protected"
check "http session on https" "$tmp/p.b" 'PROTECTED-OK'
"${c[@]}" -o "$tmp/p2.b" -b "$tmp/s.jar" "$http/protected"
check "https session on http" "$tmp/p2.b" 'PROTECTED-OK'
"${c[@]}" -o "$tmp/w3.b" -b "$tmp/s.jar" "$https/wall/3"
check "wall page with session" "$tmp/w3.b" 'WALL-OK-3.*href="/wall/4"'

# /cookies echoes what the client sent.
"${c[@]}" -o "$tmp/ck.json" -b "$tmp/s.jar" "$https/cookies"
for name in sid persist domcookie strict jsvisible nonesecure secureonly; do
    check "/cookies has $name" "$tmp/ck.json" "\"$name\": "
done

# /expire ends every session server-side, so the next page hits the wall.
"${c[@]}" -o /dev/null "$http/expire"
"${c[@]}" -D "$tmp/x.h" -o /dev/null -b "$tmp/s.jar" "$https/wall/4"
check "after /expire: wall" "$tmp/x.h" '^Location: /login\?next=/wall/4'

# /state counts hits per path.
"${c[@]}" -o "$tmp/state.json" "$http/state"
if "$python" - "$tmp/state.json" <<'EOF'; then ok "/state counts"; else bad "/state counts"; fi
import json, sys
s = json.load(open(sys.argv[1]))
assert s["hits"]["/login"] == 4, s
assert s["hits"]["/protected"] == 3, s
assert s["logins"] == 2 and s["failed_logins"] == 1 and s["sessions"] == 0, s
EOF

# Each login has its own random values, and /state reports them and persist's expiry.
pycheck "/state issued values and persist expiry" <<'EOF'
import json, re, sys, time
tmp = sys.argv[1]
def sent(name):
    text = open(f"{tmp}/{name}.h", encoding="latin-1").read()
    return dict(re.findall(r"(?mi)^Set-Cookie: ([a-z]+)=([^;\r\n]*)", text))
h, s = sent("h"), sent("s")
issued = json.load(open(f"{tmp}/state.json"))["issued"]
assert [i["cookies"] for i in issued] == [h, s], (issued, h, s)
assert not set(h.values()) & set(s.values()), (h, s)
assert len(set(s.values())) == len(s), s
for i in issued:
    assert abs(i["persist_expires"] - (time.time() + 3600)) < 30, i
EOF

# /state keeps the raw Cookie header per path and of the last browser request.
"${c[@]}" -o /dev/null -b "$tmp/s.jar" "$https/cookies"
"${c[@]}" -o "$tmp/ch.json" "$http/state"
"${c[@]}" -o /dev/null "$http/login"
"${c[@]}" -o "$tmp/ch2.json" "$http/state"
pycheck "/state raw Cookie headers" <<'EOF'
import json, sys
tmp = sys.argv[1]
st, st2 = json.load(open(f"{tmp}/ch.json")), json.load(open(f"{tmp}/ch2.json"))
sid = json.load(open(f"{tmp}/state.json"))["issued"][1]["cookies"]["sid"]
raw = st["cookie_header"]["/cookies"]
assert f"sid={sid}" in raw.split("; ") and "secureonly=" in raw, raw
assert st["last_cookie_header"] == raw, st
assert st2["last_cookie_header"] is None and st2["cookie_header"]["/cookies"] == raw
EOF

# /storage: the page reads the marker, ?set=1 writes a new one, the page reports back.
"${c[@]}" -o "$tmp/st0.b" "$https/storage"
check "/storage reads only" "$tmp/st0.b" 'var marker = null;'
for word in STORAGE-PENDING '"STORAGE-"' '"PRESENT"' '"EMPTY"' localStorage indexedDB /storage/report; do
    check "/storage page has $word" "$tmp/st0.b" "$word"
done
"${c[@]}" -o "$tmp/st1.b" "$https/storage?set=1"
"${c[@]}" -o /dev/null "$https/storage/report?status=PRESENT&local=aa&idb=bb"
"${c[@]}" -o "$tmp/st.json" "$http/state"
pycheck "/storage marker in page and /state" <<'EOF'
import json, re, sys
tmp = sys.argv[1]
st = json.load(open(f"{tmp}/st.json"))
page = open(f"{tmp}/st1.b").read()
marker = re.search(r'var marker = "([0-9a-f]{16})";', page).group(1)
assert st["storage_marker"] == marker, (st, marker)
assert st["storage_seen"] == {"status": "PRESENT", "local": "aa", "idb": "bb"}, st
EOF

# /popup: the page points its popup at the other host, and a token logs in once.
"${c[@]}" -o "$tmp/pp.b" "$blhttps/popup"
check "/popup opens about:blank" "$tmp/pp.b" '"about:blank"'
check "/popup sends the popup to localhost" "$tmp/pp.b" "var then = \"https://localhost:$sport/popup/auth\";"
check "/popup?open=data opens a data: URL" <("${c[@]}" "$https/popup?open=data") '"data:text/html,"'
check "/popup?open=https opens the sign-in page at once" <("${c[@]}" "$https/popup?open=https") 'var kind = "https";'
check "/popup?stay=1 sends the popup to the login form" <("${c[@]}" "$blhttps/popup?stay=1") "var then = \"https://localhost:$sport/login[?]next=/popup/auth&popup=stay\";"
check "/popup?close=1 sends the popup to a page that closes itself" <("${c[@]}" "$blhttps/popup?stay=1&close=1") "var then = \"https://localhost:$sport/popup/close\";"
check "/popup?land=1 sends the popup through the other host" <("${c[@]}" "$blhttps/popup?stay=1&land=1") "var then = \"https://localhost:$sport/popup/bounce[?]host=app.bl.localhost\";"
check "/popup/bounce lands on the opener's host" <("${c[@]}" -i "$https/popup/bounce?host=app.bl.localhost") "^Location: https://app.bl.localhost:$sport/login[?]next=/popup/landed&popup=land.?$"
check "/popup?land=direct sends the popup to the opener's login page" <("${c[@]}" "$blhttps/popup?stay=1&land=direct") "var then = \"https://app.bl.localhost:$sport/login[?]next=/popup/landed&popup=direct\";"
check "a popup's login page polls /popup/alive" <("${c[@]}" "$blhttps/login?popup=land") '/popup/alive'
lacks "the main window's login page does not poll" <("${c[@]}" "$blhttps/login") '/popup/alive'
check "/popup?stay=1 watches its popup close" <("${c[@]}" "$blhttps/popup?stay=1") 'var watch = "1";'
check "/popup?open=javascript posts no token" <("${c[@]}" "$https/popup?open=javascript") 'first = "javascript:" [+] load [+] "void 0";'
check "/popup/closed answers" <("${c[@]}" "$https/popup/closed") '^closed$'
check "/popup/alive answers" <("${c[@]}" "$https/popup/alive") '^alive$'
check "/popup/close closes its window" <("${c[@]}" "$https/popup/close") 'window.close()'
check "/popup/auth wants the seed cookie" <("${c[@]}" -i "$https/popup/auth") '^HTTP/1.1 403'
"${c[@]}" -D "$tmp/ps.h" -o /dev/null "$https/popup/seed"
seed=$(sed -n 's/^Set-Cookie: \(popupseed=[0-9a-f]*\);.*/\1/p' "$tmp/ps.h")
"${c[@]}" -b "$seed" -D "$tmp/pa.h" -o "$tmp/pa.b" "$https/popup/auth"
check "/popup/auth sets popupck" "$tmp/pa.h" '^Set-Cookie: popupck='
ck=$(sed -n 's/^Set-Cookie: popupck=\([0-9a-f]*\);.*/\1/p' "$tmp/pa.h")
check "/state names the last popupck" <("${c[@]}" "$https/state") "\"popupck\": \"$ck\""
check "/popup/auth posts to its opener" "$tmp/pa.b" 'window.opener.postMessage'
tok=$(sed -n 's/^var token = "\([0-9a-f]*\)";.*/\1/p' "$tmp/pa.b")
"${c[@]}" -D "$tmp/pr.h" -o /dev/null "$https/popup/redeem?token=$tok"
check "/popup/redeem logs in" "$tmp/pr.h" '^Set-Cookie: sid='
check "/popup/redeem goes to /popup/done" "$tmp/pr.h" '^Location: /popup/done\?via=token.?$'
"${c[@]}" -D "$tmp/pr2.h" -o /dev/null "$https/popup/redeem?token=$tok"
check "/popup/redeem takes a token once" "$tmp/pr2.h" '^HTTP/1.1 403'

# Cross-origin redirect after login: 127.0.0.1 -> localhost -> 127.0.0.1.
"${c[@]}" -D "$tmp/xw.h" -o /dev/null "$iphttp/xorigin"
check "xorigin without session: wall" "$tmp/xw.h" '^Location: /login\?next=/xorigin.?$'
"${c[@]}" -o /dev/null -c "$tmp/x.jar" -d user=alice -d pass=secret "$iphttp/login"
"${c[@]}" -L -D "$tmp/x.h" -o "$tmp/x.b" -b "$tmp/x.jar" "$iphttp/xorigin"
check "xorigin to localhost" "$tmp/x.h" "^Location: http://localhost:$hport/xorigin/away\\?back=127.0.0.1.?\$"
check "xorigin back to 127.0.0.1" "$tmp/x.h" "^Location: http://127.0.0.1:$hport/xorigin/home.?\$"
check "xorigin ends signed in" "$tmp/x.b" 'XORIGIN-OK'
"${c[@]}" -o "$tmp/xs.json" "$http/state"
pycheck "xorigin: no 127.0.0.1 cookie on localhost" <<'EOF'
import json, sys
ch = json.load(open(f"{sys.argv[1]}/xs.json"))["cookie_header"]
assert ch["/xorigin/away"] is None and "sid=" in ch["/xorigin/home"], ch
EOF

# http to https.
"${c[@]}" -D "$tmp/th.h" -o /dev/null "$iphttp/to-https?next=/wall/2"
check "to-https from http" "$tmp/th.h" "^Location: https://127.0.0.1:$sport/wall/2.?\$"
"${c[@]}" -D "$tmp/ts.h" -o /dev/null "$https/to-https?next=/wall/2"
check "to-https on https" "$tmp/ts.h" '^Location: /wall/2.?$'

# A *.bl.localhost host gets a real domain cookie, and logout deletes it there.
"${c[@]}" -D "$tmp/bl.h" -o /dev/null -c "$tmp/bl.jar" -d user=alice -d pass=secret "$blhttps/login"
check "bl domcookie Domain=bl.localhost" "$tmp/bl.h" "^Set-Cookie: domcookie=$v; Path=/; Domain=bl.localhost.?\$"
check "bl jar: domain cookie" "$tmp/bl.jar" '^\.bl\.localhost[[:space:]]TRUE[[:space:]]/[[:space:]][A-Z]+[[:space:]][0-9]+[[:space:]]domcookie'
"${c[@]}" -D "$tmp/bllo.h" -o /dev/null -b "$tmp/bl.jar" -c "$tmp/bl.jar" "$blhttps/logout"
check "bl /logout deletes domcookie with Domain" "$tmp/bllo.h" '^Set-Cookie: domcookie=; Path=/; Max-Age=0; Domain=bl.localhost.?$'
lacks "bl jar empty after /logout" "$tmp/bl.jar" '^[^#]'

# Scenarios, chosen per login by ?scenario= and carried by the form.
"${c[@]}" -D "$tmp/sc0.h" -o /dev/null "$http/login?scenario=bogus"
check "unknown scenario: 400" "$tmp/sc0.h" '^HTTP/1.1 400'
"${c[@]}" -o "$tmp/sc1.b" "$http/login?scenario=fail"
check "form carries the scenario" "$tmp/sc1.b" 'name="scenario" value="fail"'
"${c[@]}" -D "$tmp/f.h" -o "$tmp/f.b" -d user=alice -d pass=secret -d scenario=fail "$http/login"
check "fail: LOGIN-FAILED" "$tmp/f.b" 'LOGIN-FAILED'
lacks "fail: no cookie" "$tmp/f.h" '^Set-Cookie'
"${c[@]}" -D "$tmp/sl.h" -o /dev/null -d user=alice -d pass=secret -d scenario=shortlived "$http/login"
check "shortlived: one-second cookie" "$tmp/sl.h" '^Set-Cookie: shortlived=[0-9a-f]*; Path=/; Max-Age=1'
check "shortlived: login cookies too" "$tmp/sl.h" '^Set-Cookie: sid='
"${c[@]}" -D "$tmp/n.h" -o /dev/null -d user=alice -d pass=secret "$http/login?scenario=nocookie"
check "nocookie: 302" "$tmp/n.h" '^HTTP/1.1 302'
lacks "nocookie: no cookie" "$tmp/n.h" '^Set-Cookie'
t=$("${c[@]}" -o /dev/null -w '%{time_total}' -d user=alice -d pass=secret -d scenario=slow "$http/login")
if "$python" -c "import sys; sys.exit(float(sys.argv[1]) < 1.8)" "$t"; then ok "slow: $t s"; else bad "slow: $t s"; fi
t=$("${c[@]}" -o /dev/null -w '%{time_total}' -d user=alice -d pass=secret "$http/login")
if "$python" -c "import sys; sys.exit(float(sys.argv[1]) > 1)" "$t"; then ok "not slow: $t s"; else bad "not slow: $t s"; fi
"${c[@]}" -o /dev/null -c "$tmp/wa.jar" -d user=alice -d pass=secret -d scenario=wall-after=2 "$http/login"
for n in 1 2 3; do "${c[@]}" -D "$tmp/wa$n.h" -o /dev/null -b "$tmp/wa.jar" "$http/wall/$n"; done
check "wall-after=2: hit 1" "$tmp/wa1.h" '^HTTP/1.1 200'
check "wall-after=2: hit 2" "$tmp/wa2.h" '^HTTP/1.1 200'
check "wall-after=2: hit 3 walls" "$tmp/wa3.h" '^Location: /login\?next=/wall/3'
"${c[@]}" -o "$tmp/sc.json" "$http/state?reset=1"
pycheck "scenario logins in /state" <<'EOF'
import json, sys
st = json.load(open(f"{sys.argv[1]}/sc.json"))
last = st["issued"][-4:]
assert [i["scenario"] for i in last] == ["nocookie", "slow", "", "wall-after=2"], last
assert last[0]["cookies"] == {} and last[0]["persist_expires"] is None, last
EOF

# /state?reset=1 cleared everything; /log lists each request in order.
"${c[@]}" -o /dev/null -b "$tmp/s.jar" "$https/cookies"
"${c[@]}" -o /dev/null -d user=alice -d pass=nope "$iphttp/login"
"${c[@]}" -o "$tmp/log.json" "$http/log"
"${c[@]}" -o "$tmp/r.json" "$http/state"
pycheck "/log entries" <<'EOF'
import json, sys
tmp = sys.argv[1]
log = json.load(open(f"{tmp}/log.json"))
ready = json.load(open(f"{tmp}/ready.json"))
names = sorted(["sid", "persist", "domcookie", "strict", "jsvisible", "nonesecure", "secureonly"])
ua = log[0]["user_agent"]
assert ua and ua.startswith("curl/"), log
assert log[0] == {"method": "GET", "path": "/cookies", "scheme": "https",
                  "host": f"localhost:{ready['https_port']}", "cookies": names,
                  "user_agent": ua, "accept_language": None}, log
assert log[1] == {"method": "POST", "path": "/login", "scheme": "http",
                  "host": f"127.0.0.1:{ready['http_port']}", "cookies": [],
                  "user_agent": ua, "accept_language": None}, log
assert [e["path"] for e in log[2:]] == ["/log"], log
EOF
pycheck "/state after reset" <<'EOF'
import json, sys
st = json.load(open(f"{sys.argv[1]}/r.json"))
assert (st["logins"], st["failed_logins"], st["sessions"], len(st["issued"])) == (0, 1, 0, 0), st
assert st["storage_marker"] is None and "/wall/3" not in st["hits"], st
EOF
"${c[@]}" -o /dev/null "$http/reset"
"${c[@]}" -o "$tmp/r2.json" "$http/state"
pycheck "/reset" <<'EOF'
import json, sys
st = json.load(open(f"{sys.argv[1]}/r2.json"))
assert st["hits"] == {"/state": 1} and st["failed_logins"] == 0, st
EOF

# /logout deletes every cookie with the Domain and Path it was set with.
"${c[@]}" -D "$tmp/lo.h" -o /dev/null -b "$tmp/s.jar" -c "$tmp/s.jar" "$https/logout"
while read -r name attrs; do
    check "/logout deletes $name" "$tmp/lo.h" "^Set-Cookie: $name=; Path=/; Max-Age=0$attrs.?\$"
done <<'EOF'
sid ; HttpOnly; SameSite=Lax
persist
domcookie ; Domain=localhost
strict ; SameSite=Strict
jsvisible
nonesecure ; SameSite=None; Secure
secureonly ; Secure
EOF
lacks "jar empty after /logout" "$tmp/s.jar" '^[^#]'

"${c[@]}" -o /dev/null "$http/quit"
wait "$pid" || bad "server exit status"
pid=
echo "$fails failure(s)"
[ "$fails" -eq 0 ]
