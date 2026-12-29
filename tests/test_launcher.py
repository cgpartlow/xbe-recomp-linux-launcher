"""Runs the launcher without its window against a stand-in for GitHub, with a made-up port, GE-Proton and umu."""
import hashlib, http.server, io, json, os, subprocess, sys, tarfile, tempfile, threading, unittest, zipfile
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
        e = {"PATH": "/usr/local/bin:/usr/bin:/bin", "HOME": str(self.home), "XBE_LAUNCHER_API": self.url,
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
            self.assertEqual(sorted(t.getnames()), ["Test"] + [f"Test/{n}" for n in ("A Font.otf", "LICENSE", "Test", "game.ini", "theme.ini")])
            self.assertEqual(t.getmember("Test/Test").mode, 0o755)
            self.assertIn(b"font = A Font.otf\n", t.extractfile("Test/theme.ini").read())
        (port / "fonts/A Font.otf").unlink()
        self.assertNotEqual(subprocess.run([Path(__file__).parent.parent / "package.sh", port / "linux", out, LAUNCHER], capture_output=True).returncode, 0)


if __name__ == "__main__":
    unittest.main()
