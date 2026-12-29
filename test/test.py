import http.client, json, os, shutil, socket, sqlite3, subprocess, sys, tempfile, threading, time, urllib.parse
from pathlib import Path
HERE = Path(__file__).resolve().parent.parent; bad = 0
def check(what, ok, more=""):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", what, "" if ok else more)
T = Path(tempfile.mkdtemp()); U = "1abc2def"; G = "PPSA38500"
def dbfile(u): return T / f"system_data/savedata_prospero/{u}/db/user/savedata.db"
def q(sql, *a, u=U):
    d = sqlite3.connect(dbfile(u)); r = d.execute(sql, a).fetchall(); d.commit(); d.close(); return r
NUM = 0x1c548100
def game_saves(slot, name, num=NUM, u=U, g=G, date="2026-12-28T19:02:00.00Z"):
    q("DELETE FROM savedata WHERE title_id=? AND dir_name=?", g, f"SAVEDATASARC{slot-1:04}", u=u)
    q("INSERT INTO savedata (title_id,dir_name,main_title,sub_title,detail,user_param,mtime) VALUES (?,?,?,?,?,?,?)", g, f"SAVEDATASARC{slot-1:04}", "Grand Theft Auto VI", name, "d", num, date, u=u)
for u in (U, "00000002"):
    dbfile(u).parent.mkdir(parents=True); (T / f"user/home/{u}").mkdir(parents=True)
    q("CREATE TABLE savedata (id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,title_id NOT NULL,dir_name NOT NULL,main_title NOT NULL,sub_title,detail,tmp_dir_name,is_broken,user_param,blocks,mtime,UNIQUE(title_id,dir_name))", u=u)
(T / "data").mkdir(); (T / f"user/home/{U}/username.dat").write_bytes(b"Player One\0\0\0\0\0\0")
game_saves(1, "The End of the Road"); game_saves(2, 'Quote " \\ <b>', 0x33fc0000 ); game_saves(3, "VIModLoader", 0)
q("INSERT INTO savedata (title_id,dir_name,main_title,sub_title,user_param) VALUES ('CUSA00001','SAVEDATASARC0000','Other','Keep',5)")
q("INSERT INTO savedata (title_id,dir_name,main_title,sub_title,user_param) VALUES (?,'sce_sdmemory','GTA','(Autosave) X',5)", G)
game_saves(1, "Theirs", u="00000002", g="PPSA01547")
def start(): return subprocess.Popen([HERE / "build/test-server"], env={**os.environ, "TEST_ROOT": str(T)}, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
def ask(method, path, fields=None, headers=None, host="127.0.0.1:8097"):
    c = http.client.HTTPConnection("127.0.0.1", 8097, timeout=15)
    c.request(method, path, urllib.parse.urlencode(fields) if fields is not None else None, {"Host": host, **({"X-Save-Names": "1"} if headers is None else headers)})
    r = c.getresponse(); b = r.read(); c.close()
    return r.status, (json.loads(b) if r.getheader("Content-Type") == "application/json" else b)
def saves(): return {(g["uid"], g["title"], s["slot"]): s for g in ask("GET", "/api/saves")[1]["groups"] for s in g["saves"]}
def rename(slot, name, u=U, g=G): return ask("POST", "/api/rename", {"uid": u, "title": g, "slot": slot, "name": name})[1]
def reset(slot): return ask("POST", "/api/reset", {"uid": U, "title": G, "slot": slot})[1]
def row(slot, u=U, g=G): return q("SELECT sub_title,user_param,main_title,detail,mtime FROM savedata WHERE title_id=? AND dir_name=?", g, f"SAVEDATASARC{slot-1:04}", u=u)[0]
def others(slot): return q("SELECT * FROM savedata WHERE NOT (title_id=? AND dir_name=?) ORDER BY id", G, f"SAVEDATASARC{slot-1:04}")
p = start(); line = p.stdout.readline() + p.stdout.readline(); check("notification has the address", "8097" in line and "NOTIFY" in line, line)
s, page = ask("GET", "/"); check("page", s == 200 and b"GTA VI Save Names" in page)
d = ask("GET", "/api/saves")[1]; a = saves()
check("lists both players", len(d["groups"]) == 2 and {g["player"] for g in d["groups"]} == {"Player One", "User 00000002"} and len(a) == 4, d)
check("percent, quotes", a[U, G, 1]["percent"] == 17 and a[U, G, 2]["name"] == 'Quote " \\ <b>' and a[U, G, 2]["percent"] == 100 and a[U, G, 3]["renamed"], a)
o = others(1); r = rename(1, "  Leonida x  Malice x Replay ")
check("renames", r == {"ok": True} and row(1) == ("Leonida x Malice x Replay", 0, "Grand Theft Auto VI", "d", "2026-12-28T19:02:00.00Z"), (r, row(1)))
check("nothing else in the list changed", others(1) == o)
check("offers the game's name", saves()[U, G, 1]["game"] == "The End of the Road")
rename(1, "Zweiter"); check("renamed twice, still knows the game's name", saves()[U, G, 1]["game"] == "The End of the Road")
check("reset", reset(1) == {"ok": True} and row(1)[:2] == ("The End of the Road", NUM) and saves()[U, G, 1]["game"] == "", row(1))
check("reset without knowing the name: refused", "not known" in reset(3)["error"] and row(3)[:2] == ("VIModLoader", 0))
rename(3, "New"); check("renamed by the script before: works, no wrong way back offered", row(3)[:2] == ("New", 0) and saves()[U, G, 3]["game"] == "")
rename(1, "Mine"); game_saves(1, "Next Mission", 0x1e5c0f00, date="2026-12-29T01:00:00.00Z"); x = saves()[U, G, 1]
check("saved over: notices and offers mine", x["lost"] == "Mine" and x["name"] == "Next Mission" and x["percent"] == 18, x)
rename(1, "Mine"); check("put back; game's name is the new one", row(1)[:2] == ("Mine", 0) and saves()[U, G, 1]["game"] == "Next Mission")
game_saves(1, "Set by a script", 0, date="2026-12-30T01:00:00.00Z"); check("changed by another tool: old name isn't offered", saves()[U, G, 1]["game"] == "" and "error" in reset(1))
check("other player, other copy", rename(1, "Hers", "00000002", "PPSA01547") == {"ok": True} and row(1, "00000002", "PPSA01547")[0] == "Hers" and row(1)[0] == "Set by a script")
check("accents, emoji", rename(1, "Été ✓ 🚗 日本") == {"ok": True} and row(1)[0] == "Été ✓ 🚗 日本")
check("quotes are only text", rename(1, "x'); DROP TABLE savedata;--") == {"ok": True} and row(1)[0].startswith("x')"))
b = row(1)
for what, name in (("41 characters", "x" * 41), ("128 bytes", "日" * 40 + "日日日"), ("empty", "   "), ("control character", "a\x07"), ("long", "x" * 600)):
    check("refused: " + what, "error" in rename(1, name) and row(1) == b)
check("40 characters of 3 bytes", rename(1, "日" * 40) == {"ok": True}); b = row(1)
for what, f in (("unknown slot", {"slot": 9}), ("slot 16", {"slot": 16}), ("slot 0", {"slot": 0}), ("other game", {"title": "CUSA00001"}), ("path as user", {"uid": "../../x"}), ("no name", {"name": None})):
    f = {k: v for k, v in {"uid": U, "title": G, "slot": 1, "name": "X", **f}.items() if v is not None}
    check("refused: " + what, "error" in ask("POST", "/api/rename", f)[1] and row(1) == b)
F = {"uid": U, "title": G, "slot": 1, "name": "X"}
check("another site can't rename", ask("POST", "/api/rename", F, {})[0] == 403 and row(1) == b)
check("a site's name instead of the address: refused", ask("GET", "/api/saves", host="evil.example")[0] == 403 and ask("POST", "/api/rename", F, host="evil.example:8097")[0] == 403 and row(1) == b)
(T / "running").write_text("PPSA38500_00"); check("game open: refused and shown", "open" in rename(1, "X")["error"] and "open" in ask("GET", "/api/saves")[1]["blocked"] and row(1) == b)
(T / "running").write_text(""); check("unknown app open: refused", "error" in rename(1, "X"))
(T / "running").write_text("PPSA00001"); check("another game open: fine", rename(1, "Y") == {"ok": True}); (T / "running").unlink(); b = row(1)
k = sqlite3.connect(dbfile(U), isolation_level=None, check_same_thread=False); k.execute("BEGIN EXCLUSIVE")
threading.Timer(1.5, lambda: k.execute("COMMIT")).start(); check("list busy for a moment: waits", rename(1, "Waited") == {"ok": True} and row(1)[0] == "Waited"); b = row(1)
k.execute("BEGIN IMMEDIATE"); t = time.time(); r = rename(1, "Z"); k.execute("ROLLBACK"); check("list stays busy: says so, changes nothing", "busy" in r["error"] and 4 < time.time() - t < 8 and row(1) == b, r)
bk = T / "data/gta6-save-names/backups"; os.rename(bk, str(bk) + "x"); r = rename(1, "Z"); check("no backup: no change", "backup" in r["error"] and row(1) == b, r); os.rename(str(bk) + "x", bk)
for i in range(25): rename(1, f"n{i}")
z = sorted(bk.glob(U + "*")); d = sqlite3.connect(z[-1]); check("20 backups stay, newest is from just before", len(z) == 20 and d.execute("SELECT sub_title FROM savedata WHERE title_id=? AND dir_name='SAVEDATASARC0000'", (G,)).fetchone()[0] == "n23" and d.execute("PRAGMA integrity_check").fetchone()[0] == "ok")
idle = socket.create_connection(("127.0.0.1", 8097)); t = time.time(); saves(); check("an idle connection doesn't hold up others", time.time() - t < 1); idle.close()
for junk in (b"\r\n\r\n", b"GET\r\n\r\n", b"POST /api/rename HTTP/1.1\r\nHost: 1.1.1.1\r\nX-Save-Names: 1\r\nContent-Length: 99999999999\r\n\r\n", b"A" * 20000, b"POST /api/rename HTTP/1.1\r\nHost: 1.1.1.1\r\nX-Save-Names: 1\r\nContent-Length: 6\r\n\r\nuid=%4"):
    c = socket.create_connection(("127.0.0.1", 8097)); c.sendall(junk); c.settimeout(3)
    try: c.recv(500)
    except OSError: pass
    c.close()
check("survives junk", len(saves()) == 4)
p2 = start(); p2.stdout.readline(); p2.stdout.readline(); check("a second start replaces the first", p.wait(5) == 0 and len(saves()) == 4 and p2.poll() is None)
check("names survive the restart", saves()[U, G, 1]["name"] == "n24")
check("stop", ask("POST", "/api/stop", {})[1] == {"ok": True} and p2.wait(5) == 0)
out = p.stdout.read() + p2.stdout.read(); check("no memory errors", "ERROR" not in out and "runtime error" not in out, out[:1500])
check("integrity", q("PRAGMA integrity_check") == [("ok",)] and q("SELECT sub_title,user_param FROM savedata WHERE title_id='CUSA00001'") == [("Keep", 5)])
shutil.rmtree(T); print("failed:", bad); sys.exit(bad > 0)
