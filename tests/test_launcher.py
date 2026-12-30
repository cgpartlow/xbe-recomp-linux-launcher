"""Runs the launcher without its window against a stand-in for GitHub, with a made-up port, GE-Proton and umu."""
import hashlib, http.server, io, json, os, struct, subprocess, sys, tarfile, tempfile, threading, time, unittest, zipfile
from pathlib import Path

LAUNCHER = Path(os.environ.get("LAUNCHER", Path(__file__).parent.parent / "build/launcher")).resolve()


def tar(files, mode="w:gz"):
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode=mode) as t:
        for name, data in files.items():
            i = tarfile.TarInfo(name)
            i.size, i.mode = len(data), 0o755
            t.addfile(i, io.BytesIO(data))
    return b.getvalue()


def zipped(files):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        for name, data in files.items():
            z.writestr(name, data)
    return b.getvalue()


KEY = "0123456789abcdef0123456789abcdef"


def vdf(b):
    """shortcuts.vdf as dicts"""
    at = 0
    def text():
        nonlocal at
        end = b.index(0, at)
        t, at = b[at:end].decode(), end + 1
        return t
    def group():
        nonlocal at
        out = {}
        while b[at] != 8:
            kind = b[at]
            at += 1
            name = text()
            if kind == 0:
                out[name] = group()
            elif kind == 1:
                out[name] = text()
            else:
                assert kind == 2, kind
                out[name] = struct.unpack_from("<I", b, at)[0]
                at += 4
        at += 1
        return out
    out = group()
    assert at == len(b)
    return out["shortcuts"]


UMU = b"""#!/bin/sh
{ echo "exe=$1"; echo "proton=$PROTONPATH"; echo "prefix=$WINEPREFIX"; echo "id=$GAMEID"; echo "cwd=$PWD"
  echo "extra=$EXTRA"; ls assets; } > "$HOME/ran"
exit ${GAME_EXIT:-0}
"""


class GitHub(http.server.BaseHTTPRequestHandler):
    files, lists, hits = {}, {}, []

    def do_GET(self):
        path, _, query = self.path.partition("?")
        GitHub.hits.append(self.path)
        if path.startswith("/sgdb/"):
            return self.sgdb(path[5:], query)
        if path.startswith("/repos/"):
            q = dict(p.split("=") for p in query.split("&"))
            n, page = int(q["per_page"]), int(q["page"])
            body = json.dumps(self.lists.get(path[7:-9], [])[(page - 1) * n:page * n]).encode()
        elif path in self.files:
            body = self.files[path]
        else:
            return self.send_error(404)
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def sgdb(self, path, query):
        if self.headers.get("Authorization") != "Bearer " + KEY:
            return self.send_error(401)
        host = "http://" + self.headers["Host"]
        if path.startswith("/search/"):
            data = [{"id": 1, "name": "Test Game 2"}, {"id": 77, "name": "Test Game"}]
        else:
            kind = path.split("/")[1]
            data = [{"id": 5, "url": f"{host}/art/{kind}.{'jpg' if kind == 'heroes' else 'png'}"}] if path.endswith("/game/77") else []
        body = json.dumps({"success": True, "data": data}).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


class Launcher(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.home = Path(self.tmp.name) / "home with spaces"
        self.home.mkdir()
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), GitHub)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.url = f"http://127.0.0.1:{self.server.server_port}"
        GitHub.files, GitHub.lists, GitHub.hits = {}, {}, []
        for minor in range(1, 46):                    # more than a page, the newest first
            self.proton(f"GE-Proton10-{minor}")
        self.release("Open-Wine-Components/umu-launcher", "1.4.3", {
            "umu-launcher-1.4.3-zipapp.tar": tar({"umu/umu-run": UMU}, "w"), "umu-launcher-1.4.3.tar.gz": b"source"})
        self.port("v1.0.0", b"one")
        self.ini = self.home / "game.ini"
        self.ini.write_text(
            "# test\nname = Test Game\nid = test\nexe = Test.exe\nrepo = me/port\nasset = Test-Port*.zip\n"
            "keep = shaders.list\nenv = EXTRA=from ini\n")
        self.data = self.home / ".local/share/xbe-recomp"
        self.game = self.data / "games/test/game"

    def release(self, repo, tag, assets, digest=True, **more):
        out = []
        for name, data in assets.items():
            path = f"/dl/{repo}/{tag}/{name}"
            GitHub.files[path] = data
            out.append({"name": name, "size": len(data), "browser_download_url": self.url + path,
                        "digest": "sha256:" + hashlib.sha256(data).hexdigest() if digest else None})
        GitHub.lists.setdefault(repo, []).insert(0, {
            "tag_name": tag, "draft": False, "prerelease": False, "body": 'quotes " and ] \\ {', "assets": out, **more})

    def proton(self, tag, digest=True, bad=False):
        data = tar({f"{tag}/proton": b"#!/bin/sh\n"})
        self.release("GloriousEggroll/proton-ge-custom", tag, {
            f"{tag}-aarch64.tar.gz": b"not for this PC", f"{tag}.tar.gz": data,
            f"{tag}.sha512sum": f"{'0' * 128 if bad else hashlib.sha512(data).hexdigest()}  {tag}.tar.gz\n".encode()}, digest)

    def port(self, tag, body, **more):
        self.release("me/port", tag, {"notes.zip": b"no", f"Test-Port.{tag}.zip": zipped({
            "Test.exe": body, "version.txt": tag[1:].encode(), "assets/": b"", "shaders.list": body, "sub/x.dll": body})}, **more)

    def run_it(self, *args, code=0, **env):
        e = {"PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url, "XBE_LAUNCHER_SGDB": self.url + "/sgdb",
             "XBE_LAUNCHER_GAME": str(self.ini), **env}
        r = subprocess.run([LAUNCHER, *args], env=e, capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, code, r.stdout + r.stderr)
        return r.stdout

    def ran(self):
        return dict(l.split("=", 1) for l in (self.home / "ran").read_text().splitlines() if "=" in l)

    def test_install_and_play_latest(self):
        self.run_it("--install")
        self.assertEqual((self.game / "Test.exe").read_bytes(), b"one")
        self.run_it("--play")
        r = self.ran()
        self.assertEqual(r["exe"], str(self.game / "Test.exe"))
        self.assertEqual(r["proton"], str(self.data / "proton/GE-Proton10-45"))
        self.assertEqual(r["prefix"], str(self.data / "games/test/prefix"))
        self.assertEqual((r["cwd"], r["id"], r["extra"]), (str(self.game), "umu-test", "from ini"))

    def test_picked_version_is_kept(self):
        self.run_it("--proton", "GE-Proton10-20", "--install")
        self.run_it("--play")
        self.assertTrue(self.ran()["proton"].endswith("/GE-Proton10-20"))
        self.assertFalse((self.data / "proton/GE-Proton10-45").exists())

    def test_latest_follows_new_releases(self):
        self.run_it("--install")
        self.proton("GE-Proton11-1")
        for f in (self.data / "cache").iterdir():
            os.utime(f, (0, 0))
        self.run_it("--play")
        self.assertTrue(self.ran()["proton"].endswith("/GE-Proton11-1"))

    def test_steam_copy_is_used(self):
        d = self.home / ".local/share/Steam/compatibilitytools.d/GE-Proton10-45"
        d.mkdir(parents=True)
        (d / "proton").write_text("")
        self.run_it("--install")
        self.assertFalse(any("GE-Proton10-45/" in h for h in GitHub.hits))
        self.run_it("--play")
        self.assertEqual(self.ran()["proton"], str(d))

    def test_sha512_when_no_digest(self):
        self.proton("GE-Proton11-1", digest=False)
        self.run_it("--install")
        self.assertTrue((self.data / "proton/GE-Proton11-1/proton").exists())

    def test_damaged_proton_is_refused(self):
        self.proton("GE-Proton11-1", digest=False, bad=True)
        self.assertIn("did not download correctly", self.run_it("--install", code=1))
        self.assertFalse((self.data / "proton/GE-Proton11-1").exists())

    def test_damaged_port_is_refused(self):
        GitHub.files["/dl/me/port/v1.0.0/Test-Port.v1.0.0.zip"] += b"x"
        self.assertIn("did not download correctly", self.run_it("--install", code=1))
        self.assertFalse(self.game.exists())

    def test_update_keeps_the_players_files(self):
        self.run_it("--install")
        (self.game / "settings.toml").write_text("mine")
        (self.game / "assets").mkdir(exist_ok=True)
        (self.game / "assets/game.iso").write_text("disc")
        (self.game / "shaders.list").write_text("grown")
        self.port("v1.1.0", b"two")
        self.port("v2.0.0", b"beta", prerelease=True)
        for f in (self.data / "cache").iterdir():
            os.utime(f, (0, 0))
        self.run_it("--install")
        self.assertEqual((self.game / "Test.exe").read_bytes(), b"two")
        self.assertEqual((self.game / "sub/x.dll").read_bytes(), b"two")
        self.assertEqual((self.game / "settings.toml").read_text(), "mine")
        self.assertEqual((self.game / "shaders.list").read_text(), "grown")
        self.assertEqual((self.game / "assets/game.iso").read_text(), "disc")

    def test_offline_after_install(self):
        self.run_it("--install")
        for f in (self.data / "cache").iterdir():
            os.utime(f, (0, 0))
        self.run_it("--play", XBE_LAUNCHER_API="http://127.0.0.1:9")
        self.assertTrue(self.ran()["proton"].endswith("/GE-Proton10-45"))

    def test_crash_is_reported(self):
        self.run_it("--install")
        self.assertIn("error (3)", self.run_it("--play", code=1, GAME_EXIT="3"))

    def test_install_folder(self):
        games = self.home / "My Games"
        games.mkdir()
        (games / "something else").write_text("")
        self.run_it("--folder", str(games), "--install")
        there = games / "Test"                         # one of its own, as the folder is in use
        self.assertTrue((there / "Test.exe").exists())
        self.assertFalse(self.game.exists())
        (there / "save").write_text("mine")
        self.run_it("--folder", "~/new/place")
        self.assertEqual((self.home / "new/place/save").read_text(), "mine")
        self.assertFalse(there.exists())
        self.run_it("--play")
        self.assertEqual(self.ran()["exe"], str(self.home / "new/place/Test.exe"))

    def test_move_to_another_disk(self):
        self.run_it("--install")
        with tempfile.TemporaryDirectory(dir="/dev/shm") as other:
            self.assertNotEqual(os.stat(other).st_dev, os.stat(self.home).st_dev)
            self.run_it("--folder", other + "/a/b")
            self.assertTrue(Path(other, "a/b/Test.exe").exists())
            self.assertFalse(self.game.exists())

    def test_bad_folders(self):
        self.run_it("--install")
        for bad in ("relative", str(self.game / "inside"), "/proc/nothing"):
            self.run_it("--folder", bad, code=1)
            self.assertTrue((self.game / "Test.exe").exists(), bad)

    def steam(self, *shortcuts):
        old, now = (self.home / f".local/share/Steam/userdata/{n}/config" for n in (111, 222))
        for i, d in enumerate((old, now)):
            d.mkdir(parents=True)
            (d / "localconfig.vdf").write_text("")
            os.utime(d / "localconfig.vdf", (1000 + i, 1000 + i))
        return now

    def test_add_to_steam(self):
        config = self.steam()
        other = (b"\0" + b"0\0" + b"\2appid\0" + struct.pack("<I", 0x90000001) + b"\1AppName\0Other\0\1LaunchOptions\0-x\0"
                 b"\0tags\0\x010\0fav\0\x08\x08")
        before = b"\0shortcuts\0" + other + b"\x08\x08"
        (config / "shortcuts.vdf").write_bytes(before)
        self.run_it("--install")
        (self.home / "theme.ini").write_text("font = a.otf\nimage = back.png\nbutton_image_lit = lit.png\ncapitals = 1\n")
        for f in ("a.otf", "back.png", "lit.png"):
            (self.home / f).write_text(f)
        self.run_it("--add-to-steam")
        v = vdf((config / "shortcuts.vdf").read_bytes())
        self.assertEqual((config / "shortcuts.vdf.bak").read_bytes(), before)
        self.assertEqual(v["0"], {"appid": 0x90000001, "AppName": "Other", "LaunchOptions": "-x", "tags": {"0": "fav"}})
        self.assertEqual(v["1"]["AppName"], "Test Game")
        self.assertTrue(v["1"]["appid"] & 0x80000000)
        exe = Path(v["1"]["Exe"].strip('"'))
        self.assertTrue(os.access(exe, os.X_OK))
        self.assertEqual((exe.parent / "data/game.ini").read_text(), self.ini.read_text())
        for f in ("a.otf", "back.png", "lit.png"):
            self.assertEqual((exe.parent / "data" / f).read_text(), f)
        self.assertFalse(any("/sgdb/" in h for h in GitHub.hits))
        # again: no second entry, and the player's launch options stay
        b = (config / "shortcuts.vdf").read_bytes()
        i = b.rindex(b"LaunchOptions\0") + 14
        (config / "shortcuts.vdf").write_bytes(b[:i] + b"A=1 %command%" + b[i:])
        self.run_it("--add-to-steam")
        v = vdf((config / "shortcuts.vdf").read_bytes())
        self.assertEqual((len(v), v["1"]["LaunchOptions"]), (2, "A=1 %command%"))
        # the copy Steam starts works by itself
        self.run_it("--play", XBE_LAUNCHER_GAME=str(exe.parent / "data/game.ini"))

    def test_steam_artwork(self):
        config = self.steam()
        for kind, ext in (("grids", "png"), ("heroes", "jpg"), ("logos", "png"), ("icons", "png")):
            GitHub.files[f"/art/{kind}.{ext}"] = kind.encode()
        self.run_it("--install")
        key = self.data / "steamgriddb.conf"
        key.write_text(f'header = "Authorization: Bearer {KEY}"\n')
        self.run_it("--add-to-steam")
        v = vdf((config / "shortcuts.vdf").read_bytes())["0"]
        n = v["appid"]
        self.assertEqual(sorted(p.name for p in (config / "grid").iterdir()),
                         sorted([f"{n}.png", f"{n}p.png", f"{n}_hero.jpg", f"{n}_logo.png", f"{n}_icon.png"]))
        self.assertEqual(v["icon"], str(config / f"grid/{n}_icon.png"))
        # the player's own picture stays
        (config / f"grid/{n}p.png").write_text("mine")
        self.run_it("--add-to-steam")
        self.assertEqual((config / f"grid/{n}p.png").read_text(), "mine")
        # a wrong key still adds the game
        for p in (config / "grid").iterdir():
            p.unlink()
        key.write_text('header = "Authorization: Bearer wrong"\n')
        self.assertIn("is the key right", self.run_it("--add-to-steam"))

    def test_artwork_the_port_makes(self):
        config = self.steam()
        self.ini.write_text(self.ini.read_text() + "steam_art = steam\n")
        (self.home / "steam").mkdir()
        (self.home / "steam/words.txt").write_text("words")
        make = self.home / "steam/make.py"
        make.write_text("import os, sys\nout, port, prefix = sys.argv[1:]\n"
                        "if not os.path.exists(port + '/assets/disc'): sys.exit(3)\n"
                        "assert prefix.endswith('/prefix')\n"
                        "for n in 'portrait wide hero logo icon'.split(): open(f'{out}/{n}.png', 'w').write(n)\n")
        self.run_it("--install")
        self.assertIn("choose your game", self.run_it("--add-to-steam"))        # not before there is a game
        (self.game / "assets").mkdir(exist_ok=True)
        (self.game / "assets/disc").write_text("")
        self.run_it("--add-to-steam")
        v = vdf((config / "shortcuts.vdf").read_bytes())["0"]
        n = v["appid"]
        self.assertEqual({p.name: p.read_text() for p in (config / "grid").iterdir()},
                         {f"{n}p.png": "portrait", f"{n}.png": "wide", f"{n}_hero.png": "hero", f"{n}_logo.png": "logo",
                          f"{n}_icon.png": "icon"})
        self.assertEqual(v["icon"], str(config / f"grid/{n}_icon.png"))
        self.assertFalse(any("/sgdb/" in h for h in GitHub.hits))
        (config / f"grid/{n}p.png").write_text("mine")
        self.run_it("--add-to-steam", XBE_LAUNCHER_GAME=str(self.data / "games/test/launcher/data/game.ini"))   # the copy too
        self.assertEqual((config / f"grid/{n}p.png").read_text(), "mine")
        # with a key, SteamGridDB's take the place of the launcher's, not of the player's; what it lacks stays
        pictures = lambda: {p.name[len(str(n)):]: p.read_text() for p in (config / "grid").iterdir()}
        for kind, ext in (("grids", "png"), ("heroes", "jpg"), ("logos", "png")):
            GitHub.files[f"/art/{kind}.{ext}"] = kind.encode()
        key = self.data / "steamgriddb.conf"
        key.write_text(f'header = "Authorization: Bearer {KEY}"\n')
        self.run_it("--add-to-steam")
        theirs = {"p.png": "mine", ".png": "grids", "_hero.jpg": "heroes", "_logo.png": "logos", "_icon.png": "icon"}
        self.assertEqual(pictures(), theirs)
        key.write_text('header = "Authorization: Bearer wrong"\n')             # nothing lost if it can't be reached
        self.assertIn("is the key right", self.run_it("--add-to-steam"))
        self.assertEqual(pictures(), theirs)
        key.unlink()                                                             # and back again
        self.run_it("--add-to-steam")
        self.assertEqual(pictures(), {"p.png": "mine", ".png": "wide", "_hero.png": "hero", "_logo.png": "logo", "_icon.png": "icon"})
        make.write_text("raise SystemExit('broken')")
        self.assertIn("could not be made", self.run_it("--add-to-steam"))

    def test_what_steam_starts(self):
        config = self.steam()
        self.run_it("--install")
        self.run_it("--add-to-steam")
        entry = lambda: next(iter(vdf((config / "shortcuts.vdf").read_bytes()).values()))
        copy = self.data / "games/test/launcher"
        first = entry()
        self.assertEqual(first["Exe"], f'"{copy}/start"')                 # the game itself, if nobody says otherwise
        b = (config / "shortcuts.vdf").read_bytes()
        i = b.rindex(b"LaunchOptions\0") + 14
        (config / "shortcuts.vdf").write_bytes(b[:i] + b"A=1 %command%" + b[i:])
        GitHub.hits.clear()
        r = subprocess.run([copy / "start"], env={"PATH": "/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url}, timeout=60)
        self.assertEqual((r.returncode, self.ran()["exe"], GitHub.hits), (0, str(self.game / "Test.exe"), []))
        # the other way, and back: only what it starts changes
        self.assertIn("starts this launcher", self.run_it("--steam-starts", "launcher"))
        self.assertEqual(entry(), {**first, "Exe": f'"{copy}/launcher"', "LaunchOptions": "A=1 %command%"})
        self.run_it("--add-to-steam")                                     # bringing it up to date keeps the choice
        self.assertEqual(entry()["Exe"], f'"{copy}/launcher"')
        self.assertIn("starts the game", self.run_it("--steam-starts", "game"))
        self.assertEqual(entry(), {**first, "LaunchOptions": "A=1 %command%"})
        self.run_it("--remove-from-steam")
        self.run_it("--steam-starts", "launcher")                         # not there yet: added so
        self.assertEqual(entry()["Exe"], f'"{copy}/launcher"')

    def test_remove_from_steam(self):
        config = self.steam()
        other = lambda i: (f"\0{i}\0".encode() + b"\2appid\0" + struct.pack("<I", 0x90000001 + i) + b"\1AppName\0Other\0\0tags\0\x08\x08")
        self.ini.write_text(self.ini.read_text() + "steam_art = steam\n")
        (self.home / "steam").mkdir()
        (self.home / "steam/make.py").write_text(
            "import sys\nfor n in 'portrait wide hero logo icon'.split(): open(f'{sys.argv[1]}/{n}.png', 'w').write(n)\n")
        before = b"\0shortcuts\0" + other(0) + b"\x08\x08"
        (config / "shortcuts.vdf").write_bytes(before)
        self.run_it("--install")
        self.run_it("--remove-from-steam")                                # not there: nothing changes
        self.assertEqual((config / "shortcuts.vdf").read_bytes(), before)
        self.run_it("--add-to-steam")
        b = (config / "shortcuts.vdf").read_bytes()
        (config / "shortcuts.vdf").write_bytes(b[:-2] + other(2) + b[-2:])     # another added after it
        n = vdf(b)["1"]["appid"]
        (config / f"grid/{n}_hero.png").write_text("mine")
        self.run_it("--remove-from-steam")
        self.assertEqual((config / "shortcuts.vdf").read_bytes(),
                         b"\0shortcuts\0" + other(0) + b"\x001\0" + other(2)[3:] + b"\x08\x08")
        self.assertEqual([p.name for p in (config / "grid").iterdir()], [f"{n}_hero.png"])
        self.assertFalse((self.data / "games/test/launcher").exists())
        self.assertTrue((self.game / "Test.exe").exists())

    PLAYERS = ["assets/game.iso", "hdd/save", "saves/UDATA/save", "settings.toml", "textures/mine/b.png"]

    def files_in(self, folder):
        return sorted(str(p.relative_to(folder)) for p in folder.rglob("*") if p.is_file())

    def fill(self, folder):
        for f in self.PLAYERS + ["textures/generated/a.png", "shader_cache/c", "logs/d"]:
            (folder / f).parent.mkdir(parents=True, exist_ok=True)
            (folder / f).write_text(f)

    def test_uninstall(self):
        self.run_it("--uninstall", code=1)                                # nothing to uninstall
        self.run_it("--install")
        self.fill(self.game)
        outside = Path(self.tmp.name) / "outside"
        outside.mkdir()
        (outside / "file").write_text("x")
        (self.game / "sub/link").symlink_to(outside)
        prefix = self.data / "games/test/prefix"
        (prefix / "dosdevices").mkdir(parents=True)
        (prefix / "dosdevices/z:").symlink_to(outside)
        self.run_it("--uninstall")
        self.assertEqual(self.files_in(self.game), self.PLAYERS)
        self.assertFalse(prefix.exists())
        self.assertTrue((outside / "file").exists())                      # a link goes, not what it points to
        self.run_it("--install")                                          # and back, with what was kept
        self.assertEqual((self.game / "hdd/save").read_text(), "hdd/save")
        self.assertTrue((self.game / "Test.exe").exists())

    def test_uninstall_leaves_others_files(self):
        """a folder the port shares with other things"""
        shared = self.home / "Downloads"
        self.run_it("--folder", str(shared), "--install")
        self.fill(shared)
        (shared / "holiday photos").mkdir()
        (shared / "holiday photos/1.jpg").write_text("x")
        (shared / "notes.txt").write_text("x")
        self.run_it("--uninstall")
        self.assertEqual(self.files_in(shared), sorted(self.PLAYERS + ["holiday photos/1.jpg", "logs/d", "notes.txt"]))

    def test_uninstall_from_before_the_list(self):
        self.run_it("--install")
        (self.game / "launcher-files.txt").unlink()
        self.run_it("--uninstall")
        self.assertFalse(self.game.exists())                              # and no empty folder stays
        self.run_it("--install")
        self.fill(self.game)
        (self.game / "launcher-files.txt").unlink()
        self.run_it("--uninstall")
        self.assertEqual(self.files_in(self.game), self.PLAYERS)

    def test_what_proton_leaves_running(self):
        """a helper that stays after the game keeps neither the launcher waiting nor the next start"""
        self.run_it("--install")
        (self.data / "umu/umu-run").write_text(
            '#!/bin/sh\nh="$HOME/helper"\n[ -e "$h" ] && while kill -0 $(cat "$h") 2>/dev/null; do sleep .1; done\n'
            'sleep 100 &\necho $! > "$h"\necho played >> "$HOME/plays"\n')
        for n in (1, 2):
            self.run_it("--play")
            self.assertEqual((self.home / "plays").read_text().count("played"), n)

    def test_the_game_starts_itself_again(self):
        """the launcher waits for the one that takes its place, and a second launcher leaves it alone"""
        self.run_it("--install")
        (self.data / "umu/umu-run").write_text('#!/bin/bash\n(exec -a "$1" sleep 7) &\nexit 0\n')
        first = subprocess.Popen([LAUNCHER, "--play"], stdout=subprocess.DEVNULL, env={
            "PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url,
            "XBE_LAUNCHER_GAME": str(self.ini)})
        time.sleep(2)
        self.assertIsNone(first.poll())
        self.assertIn("still running", self.run_it("--play", code=1))
        self.assertIn("still running", self.run_it("--uninstall", code=1))
        self.assertEqual(first.wait(20), 0)

    def test_asked_to_end(self):
        """Steam's Exit game ends the launcher: the game goes with it, and can be played again"""
        self.run_it("--install")
        (self.data / "umu/umu-run").write_text('#!/bin/bash\n(exec -a "$1" setsid sleep 60) &\necho $! > "$HOME/pid"\nwait\n')
        for how in ("--start", "--play"):
            p = subprocess.Popen([LAUNCHER, how], stdout=subprocess.DEVNULL, env={
                "PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url,
                "XBE_LAUNCHER_GAME": str(self.ini)})
            time.sleep(2)
            game = int((self.home / "pid").read_text())
            runs = lambda: (cmd := Path(f"/proc/{game}/cmdline")).exists() and cmd.read_bytes() != b""   # empty: ended, not collected yet
            self.assertTrue(runs())
            p.terminate()
            self.assertEqual(p.wait(10), 1)
            self.assertFalse(runs())

    def test_shortcut(self):
        (self.home / "Desktop").mkdir()
        self.run_it("--install")
        self.run_it("--create-shortcut")
        spots = [self.home / "Desktop/xbe-recomp-test.desktop", self.home / ".local/share/applications/xbe-recomp-test.desktop"]
        for p in spots:
            self.assertTrue(os.access(p, os.X_OK))
        entry = dict(l.split("=", 1) for l in spots[0].read_text().splitlines() if "=" in l)
        copy = self.data / "games/test/launcher/launcher"
        self.assertEqual((entry["Name"], entry["Exec"]), ("Test Game", f'"{copy}" --start'))
        # it starts the game with what is here: nobody is asked for anything, however old the last look is
        for p in (self.data / "cache").iterdir():
            os.utime(p, (1000, 1000))
        GitHub.hits.clear()
        subprocess.run([copy, "--start"], check=True, capture_output=True, timeout=30,
                       env={"PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url})
        self.assertEqual(self.ran()["exe"], str(self.game / "Test.exe"))
        self.assertTrue(self.ran()["proton"].endswith("GE-Proton10-45"))
        self.assertEqual(GitHub.hits, [])
        # Steam needs the copy as well: it goes with the last of the two
        self.steam()
        self.run_it("--add-to-steam")
        self.run_it("--remove-shortcut")
        self.assertFalse(any(p.exists() for p in spots))
        self.assertTrue(copy.exists())
        self.run_it("--create-shortcut")
        self.run_it("--remove-from-steam")
        self.assertTrue(copy.exists())
        self.run_it("--uninstall")
        self.assertFalse(any(p.exists() for p in spots) or copy.exists())

    def test_shortcut_with_a_newer_proton_out(self):
        self.run_it("--install")
        self.proton("GE-Proton11-1")
        self.run_it("--refresh")
        for p in (self.data / "cache").iterdir():
            os.utime(p, (1000, 1000))
        self.run_it("--refresh")
        self.run_it("--start")
        self.assertTrue(self.ran()["proton"].endswith("GE-Proton10-45"))     # the one that is here, no download

    def test_strange_shortcuts_are_left_alone(self):
        config = self.steam()
        for bad in (b"\0shortcuts\0\x000\0\x01cut", b"something else entirely", b"\0shortcuts\0\x000\0\x63odd\0\x08\x08\x08"):
            (config / "shortcuts.vdf").write_bytes(bad)
            self.run_it("--install")
            self.run_it("--add-to-steam", code=1)
            self.assertEqual((config / "shortcuts.vdf").read_bytes(), bad)

    def test_no_steam(self):
        self.run_it("--install")
        self.assertIn("Steam was not found", self.run_it("--add-to-steam", code=1))

    def test_package(self):
        port = self.home / "port"
        (port / "linux").mkdir(parents=True)
        (port / "fonts").mkdir()
        (port / "fonts/A Font.otf").write_bytes(b"font")
        (port / "linux/game.ini").write_text(self.ini.read_text())
        (port / "linux/theme.ini").write_text("text = #ffffff\r\nfont = ../fonts/A Font.otf\r\n")
        out = self.home / "out.tar.gz"
        subprocess.run([Path(__file__).parent.parent / "package.sh", port / "linux", out, LAUNCHER], check=True, capture_output=True)
        with tarfile.open(out) as t:
            self.assertEqual(sorted(t.getnames()), [
                "Test", "Test/Test", "Test/data", "Test/data/LICENSE", "Test/data/game.ini", "Test/data/look",
                "Test/data/look/A Font.otf", "Test/data/theme.ini"])
            self.assertEqual(t.getmember("Test/Test").mode, 0o755)
            self.assertIn(b"font = look/A Font.otf\n", t.extractfile("Test/data/theme.ini").read())
            t.extractall(self.home, filter="data")
        # as a player has it: beside the launcher only its log
        mine = self.home / "Test"
        env = {"PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url}
        for _ in range(2):
            subprocess.run([mine / "Test", "--install"], env=env, check=True, capture_output=True, timeout=60)
        self.assertEqual(sorted(p.name for p in mine.iterdir()), ["Test", "data", "launcher.log"])
        self.assertIn("== Installed", (mine / "launcher.log").read_text())
        self.assertFalse((self.data / "games/test/launcher.log").exists())
        # the copy the shortcut starts has the font too, and what an older one left is gone
        copy = self.data / "games/test/launcher"
        copy.mkdir()
        (copy / "theme.ini").write_text("old")
        subprocess.run([mine / "Test", "--create-shortcut"], env=env, check=True, capture_output=True, timeout=60)
        self.assertEqual(sorted(p.name for p in copy.iterdir()), ["data", "launcher", "start"])
        self.assertEqual((copy / "data/look/A Font.otf").read_bytes(), b"font")
        (port / "fonts/A Font.otf").unlink()
        self.assertNotEqual(subprocess.run([Path(__file__).parent.parent / "package.sh", port / "linux", out, LAUNCHER], capture_output=True).returncode, 0)


if __name__ == "__main__":
    unittest.main()
