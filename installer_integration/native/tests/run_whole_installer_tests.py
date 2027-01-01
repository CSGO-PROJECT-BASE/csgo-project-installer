# The whole installer, without its window, against a made-up Steam, made-up servers and a
# made-up game (28 Dec 2026):  python run_whole_installer_tests.py <folder with the built checks> [part of a name]
# Every check compares the whole game folder before and after.
import gzip, hashlib, http.server, json, os, re, shutil, socketserver, subprocess, sys, tempfile, threading, time, winreg

PROGRAM = os.path.join(os.path.abspath(sys.argv[1]), "whole_installer_tests.exe")
ONLY = sys.argv[2] if len(sys.argv) > 2 else ""
WORK = tempfile.mkdtemp(prefix="cs whole installer ")
PORT = 3121
OWN_NOTES = {".cs_manifest.json", ".cs_filecheck.txt", "CSGO Project installer.exe"}
failed = []
HERE = os.path.dirname(os.path.abspath(__file__))
LINES = os.path.join(HERE, "steam_log_lines")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def noise(name, size):
    block = hashlib.sha512(name.encode()).digest()
    return b"".join(hashlib.sha256(block + i.to_bytes(4, "big")).digest() for i in range(size // 32 + 1))[:size]


# ---- the made-up CS:GO, as Steam has it, and our release ----
PAK, DUST = noise("pak", 2_600_000), noise("dust", 1_500_000)
CSGO = {"csgo/pak01_001.vpk": PAK, "csgo/maps/de_dust2.bsp": DUST, "csgo/scripts/weapons.txt": noise("weapons", 3000),
        "bin/engine.dll": noise("engine", 1_200_000), "csgo/pak01_dir.vpk": noise("valves index", 9000)}
MAP = noise("our map", 700_000)
OURS = {"CsgoProjectLauncher.exe": noise("launcher", 50_000), "csgo/pak01_dir.vpk": noise("our index", 9100),
        "csgo/maps/de_ours.bsp": MAP, "csgo/pak01_200.vpk": noise("our pack", 1_800_000)}
PIECES = {"ui/maps/dust2.png": [("csgo/maps/de_dust2.bsp", 1000, 5000)],
          "csgo/models/sticker.mdl": [("csgo/pak01_001.vpk", 7000, 900), ("csgo/pak01_001.vpk", 2_000_000, 300)]}
LEFT_OUT = {"csgo/materials/dust2/wall.vmt": [("csgo/maps/de_dust2.bsp", 40_000, 700)]}
PLAYERS = {"csgo/cfg/autoexec.cfg": b"bind x", "csgo/cfg/config.cfg": b"sensitivity 1", "csgo/my own notes.txt": b"mine", "csgo/cs_clips/a.mp4": b"clip"}


def cut(parts):
    return b"".join(CSGO[f][at:at + size] for f, at, size in parts)


RELEASE = {k: v for k, v in CSGO.items() if k not in OURS}
RELEASE.update(OURS)
RELEASE.update({k: cut(v) for k, v in PIECES.items()})
DUSTS = {k: cut(v) for k, v in LEFT_OUT.items()}


def update_list(version, files, marked=True):
    out = []
    for path, data in files.items():
        entry = {"path": path, "sha256": sha(data), "size": len(data), "r2_key": f"files/{sha(data)}.gz"}
        parts = PIECES.get(path) or LEFT_OUT.get(path)
        if marked and (parts or (path in CSGO and CSGO[path] == data)):
            entry["from_csgo"] = True
        if marked and parts:
            entry["made_from"] = [{"file": f, "at": at, "size": size} for f, at, size in parts]
        if marked and path in LEFT_OUT:
            entry["only_if_there"] = True
        out.append(entry)
    return json.dumps({"version": version, "files": out, **({"valve_marked": True} if marked else {})}).encode()


# ---- our address: has everything, Valve's too, as the real one still does ----
class Server(http.server.BaseHTTPRequestHandler):
    files, asked, reports, slow = {}, [], [], 0

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.answer(False)

    def do_GET(self):
        self.answer(True)

    def do_POST(self):
        Server.reports.append(self.rfile.read(int(self.headers.get("Content-Length", 0))).decode("utf-8", "replace"))
        self.send_response(200)
        self.send_header("Content-Length", "2")
        self.end_headers()
        self.wfile.write(b"{}")

    def answer(self, body):
        Server.asked.append(self.path)
        data = Server.files.get(self.path)
        self.send_response(200 if data is not None else 404)
        self.send_header("Content-Length", str(len(data or b"")))
        self.end_headers()
        if not body or not data:
            return
        try:
            for at in range(0, len(data), 65536):
                self.wfile.write(data[at:at + 65536])
                if Server.slow and self.path.startswith("/files/"):
                    time.sleep(Server.slow)
        except OSError:
            pass


class Threads(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True

    def handle_error(self, *args):
        pass


def publish(listed, *sets):
    Server.files = {"/manifest.json": listed, "/release_config.json": b'{"version":"9.9.9"}'}
    for files in sets:
        for data in files.values():
            Server.files[f"/files/{sha(data)}.gz"] = gzip.compress(data, 1)


VALVES = {f"/files/{sha(d)}.gz" for d in list(CSGO.values()) + [RELEASE[p] for p in PIECES] + list(DUSTS.values())}


# ---- folders ----
def put(folder, files):
    for path, data in files.items():
        full = os.path.join(folder, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as f:
            f.write(data)


def everything(folder):
    """name: (fingerprint, last written, place on the drive)"""
    out = {}
    for base, _, names in os.walk(folder):
        for name in names:
            full = os.path.join(base, name)
            key = os.path.relpath(full, folder).replace("\\", "/")
            info = os.stat(full)
            with open(full, "rb") as f:
                out[key] = (sha(f.read()), info.st_mtime_ns, info.st_ino)
    return out


def content(state):
    return {k: v[0] for k, v in state.items() if k.lower() not in OWN_NOTES}


# ---- Steam ----
class Steam:
    def __init__(self, name, files=None, folder=True):
        self.root = os.path.join(WORK, name, "steam")
        self.game = os.path.join(self.root, "steamapps", "common", "csgo legacy")
        if folder:
            put(self.root, {"steam.exe": b"", "logs/gameprocess_log.txt": b"", "logs/content_log.txt": b""})
        if files is not None:
            self.install(files)

    def install(self, files):
        put(self.game, files)
        put(self.root, {"steamapps/appmanifest_4465480.acf":
                        b'"AppState"\n{\n\t"appid"\t\t"4465480"\n\t"StateFlags"\t\t"4"\n\t"installdir"\t\t"csgo legacy"\n}\n'})

    def real(self, name, first=0, last=None, log="content_log.txt"):
        """Steam's own lines of the real test (steam_log_lines), as if they came now."""
        with open(os.path.join(LINES, name), encoding="utf-8") as f:
            lines = [time.strftime("[%Y-%m-%d %H:%M:%S]") + l[21:] for l in f.read().splitlines()[first:last]]
        with open(os.path.join(self.root, "logs", log), "a", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")

    def check(self, files):
        """What Steam's check does: its log, and right files. Writes INTO the file, the worst case for shared ones."""
        def line(words):
            with open(os.path.join(self.root, "logs", "content_log.txt"), "a") as f:
                f.write(time.strftime("[%Y-%m-%d %H:%M:%S] ") + words + "\n")
        line("Start validating appID 4465480 on BuildID 22100934")
        for path, data in files.items():
            full = os.path.join(self.game, path)
            if not os.path.exists(full) or open(full, "rb").read() != data:
                put(self.game, {path: data})
        time.sleep(1)
        line("AppID 4465480 scheduler finished : removed from schedule (result No Error, state 0xc)")


def run(action, game, steam, answers="", on=None, language="en", ours=False, kill=None, limit=240, closed=False, more=None):
    """Plays one run. `on`: {words in a line: what happens then}. Gives back all lines."""
    env = dict(os.environ, CS_INSTALLER_TEST="1", CS_PATCH_BASE_URL=f"http://127.0.0.1:{PORT}", CS_HELP_URL=f"http://127.0.0.1:{PORT}",
               CS_STATS_URL=f"http://127.0.0.1:{PORT}/stats", CS_NO_SELF_DELETE="1",
               CS_TEST_STEAM_FOLDER=steam.root, CS_TEST_ASKED_BEFORE="1" if ours else "0")
    if closed:
        env["CS_TEST_STEAM_CLOSED"] = "1"
    env.update(more or {})
    Server.asked, Server.reports = [], []
    work = tempfile.mkdtemp(dir=WORK)
    p = subprocess.Popen([PROGRAM, action, game, work, answers, language], env=env, stdout=subprocess.PIPE, encoding="utf-8",
                         errors="replace", creationflags=0x08000000)
    timer = threading.Timer(limit, p.kill)
    timer.start()
    lines, left = [], dict(on or {})
    for line in p.stdout:
        lines.append(line.rstrip("\n"))
        for words in [w for w in left if w in line]:
            left.pop(words)()
        if kill and kill in line:
            p.kill()
    p.wait()
    timer.cancel()
    return lines


def show(lines):
    print("      " + "\n      ".join(lines[-25:]), flush=True)


def check(name, ok, lines=()):
    print(("PASS  " if ok else "FAIL  ") + name, flush=True)
    if not ok:
        failed.append(name)
        show(list(lines))


def ended(lines, how):
    return any(l.startswith("END|" + how) for l in lines)


def spoken(lines, words):
    return any(words in l for l in lines if l.startswith(("QUESTION|", "MESSAGE|")))


def heard(*words, limit=20):
    """A report with all these words reached us. It goes out on its own, so it can come after the program's last line."""
    until = time.monotonic() + limit
    while True:
        if any(all(w in r for w in words) for r in list(Server.reports)):
            return True
        if time.monotonic() > until:
            return False
        time.sleep(0.05)


def enter_is_no(lines):
    """Every question was there, and the Enter key presses "Not now" (2), never the yes (1)."""
    asked = [l for l in lines if l.startswith("QUESTION|")]
    return bool(asked) and all("[1 " in l and "[2 Not now]" in l and l.endswith("[Enter 2]") for l in asked)


def never_ours():
    return not [a for a in Server.asked if a in VALVES]


def new_place(name, extra=()):
    game = os.path.join(WORK, name, "CSGO Project")
    put(game, RELEASE)
    put(game, PLAYERS)
    put(game, {".cs_manifest.json": update_list("9.9.9", {**RELEASE, **DUSTS})})
    for files in extra:
        put(game, files)
    return game


def spoil(game, path):
    """Same size, another content, and the times put back, as real damage does."""
    full = os.path.join(game, path)
    info = os.stat(full)
    with open(full, "r+b") as f:
        f.seek(info.st_size // 2)
        old = f.read(1)
        f.seek(info.st_size // 2)
        f.write(bytes([old[0] ^ 255]))
    os.utime(full, ns=(info.st_atime_ns, info.st_mtime_ns))


def only_these_differ(before, after, names):
    return {k for k in {*before, *after} if before.get(k) != after.get(k) and k.lower() not in OWN_NOTES} == set(names)


GOOD = {k: sha(v) for k, v in {**RELEASE, **PLAYERS}.items()}
KINDS = {"a big Valve file": "csgo/pak01_001.vpk", "a small Valve file": "csgo/scripts/weapons.txt", "a Valve program": "bin/engine.dll",
         "one of ours": "csgo/maps/de_ours.bsp", "a Valve file we changed": "csgo/pak01_dir.vpk", "a map picture": "ui/maps/dust2.png",
         "a sticker part": "csgo/models/sticker.mdl", "a Dust II copy an old player has": "csgo/materials/dust2/wall.vmt"}


def normal():
    publish(update_list("9.9.9", {**RELEASE, **DUSTS}), RELEASE, CSGO, DUSTS)


# ---- the checks ----
def install_players_own():
    steam = Steam("a", CSGO)
    put(steam.game, {"csgo/cfg/his.cfg": b"his own"})
    before = everything(steam.root)
    game = os.path.join(WORK, "a", "CSGO Project")
    lines = run("install", game, steam)
    after = everything(game)
    check("new install: everything right, no Dust II copies", ended(lines, "finished") and content(after) == {k: sha(v) for k, v in RELEASE.items()}, lines)
    check("new install: no Valve file asked from us", never_ours() and any(a.startswith("/files/") for a in Server.asked), Server.asked)
    check("new install: the player's own CS:GO untouched", everything(steam.root) == before)
    check("new install: nothing shared with the player's own CS:GO", not {v[2] for v in after.values()} & {v[2] for v in before.values()})
    check("new install: Steam's copy is not offered for removal", not spoken(lines, "uninstall window"), lines)


def install_by_steam():
    steam = Steam("b")
    game = os.path.join(WORK, "b", "CSGO Project")
    lines = run("install", game, steam, on={"STATUS|Get CS:GO from Steam": lambda: steam.install(CSGO)})
    after, theirs = everything(game), everything(steam.game)
    check("Steam downloads it, then our files", ended(lines, "finished") and content(after) == {k: sha(v) for k, v in RELEASE.items()} and never_ours(), lines)
    check("only big files are shared, no programs", after["csgo/pak01_001.vpk"][2] == theirs["csgo/pak01_001.vpk"][2] and
          after["bin/engine.dll"][2] != theirs["bin/engine.dll"][2] and after["csgo/scripts/weapons.txt"][2] != theirs["csgo/scripts/weapons.txt"][2])
    check("then Steam's copy may go", spoken(lines, "uninstall window"), lines)
    # Steam writes into a shared file, and the player runs Repair.
    spoil(steam.game, "csgo/pak01_001.vpk")
    check("(a file Steam writes into is wrong here too)", everything(game)["csgo/pak01_001.vpk"][0] != GOOD["csgo/pak01_001.vpk"])
    lines = run("repair", game, steam, ours=True, on={"STATUS|Steam is checking": lambda: steam.check(CSGO)})
    after, theirs = everything(game), everything(steam.game)
    check("a shared file that changed: right again, a real copy of its own", ended(lines, "finished") and content(after) == {k: sha(v) for k, v in RELEASE.items()} and
          after["csgo/pak01_001.vpk"][2] != theirs["csgo/pak01_001.vpk"][2] and never_ours(), lines)
    shared = everything(game)["csgo/maps/de_dust2.bsp"]
    spoil(game, "csgo/maps/de_dust2.bsp")
    put(steam.game, {"csgo/maps/x": b""})
    os.remove(os.path.join(steam.game, "csgo/maps/de_dust2.bsp"))
    put(steam.game, {"csgo/maps/de_dust2.bsp": DUST})
    lines = run("repair", game, steam, ours=True)
    check("a shared file, Steam's is right: ours replaced, not written into", ended(lines, "finished") and everything(game)["csgo/maps/de_dust2.bsp"][2] != shared[2] and
          content(everything(game)) == {k: sha(v) for k, v in RELEASE.items()}, lines)


def repair_each():
    steam = Steam("c", CSGO)
    theirs = everything(steam.root)
    game = new_place("c", [DUSTS])
    good = {**GOOD, **{k: sha(v) for k, v in DUSTS.items()}}
    for how, what in (("broken", spoil), ("missing", lambda g, p: os.remove(os.path.join(g, p)))):
        for name, path in KINDS.items():
            if how == "missing" and path in LEFT_OUT:
                continue
            before = everything(game)
            what(game, path)
            lines = run("repair", game, steam)
            after = everything(game)
            check(f"{how}: {name}, only that file changed", ended(lines, "finished") and content(after) == good and
                  only_these_differ(before, after, [path]) and never_ours() and not spoken(lines, ""), lines)
    os.remove(os.path.join(game, "csgo/materials/dust2/wall.vmt"))
    before = everything(game)
    lines = run("repair", game, steam)
    check("a missing Dust II copy stays away, nothing else changes", ended(lines, "finished") and only_these_differ(before, everything(game), []), lines)
    put(game, DUSTS)
    before = everything(game)
    for path in KINDS.values():
        spoil(game, path)
    put(game, {"csgo/pak01_dir.vpk": CSGO["csgo/pak01_dir.vpk"]})
    os.remove(os.path.join(game, "csgo/pak01_200.vpk"))
    lines = run("repair", game, steam)
    after = everything(game)
    check("all kinds together, one missing, and Valve's clean file where ours is changed", ended(lines, "finished") and content(after) == good and
          only_these_differ(before, after, [*KINDS.values(), "csgo/pak01_200.vpk"]) and never_ours(), lines)
    check("the player's own CS:GO untouched by all repairs", everything(steam.root) == theirs)
    before = everything(game)
    lines = run("repair", game, steam)
    check("nothing broken: nothing touched, nothing fetched", ended(lines, "finished") and only_these_differ(before, everything(game), []) and
          not [a for a in Server.asked if a.startswith("/files/")], lines)


def players_copy_wrong_too():
    changed = {**CSGO, "csgo/scripts/weapons.txt": b"his own weapons"}
    steam = Steam("d", changed)
    theirs = everything(steam.root)
    game = new_place("d")
    for path in ("csgo/scripts/weapons.txt", "csgo/maps/de_ours.bsp"):
        spoil(game, path)
    broken = everything(game)
    lines = run("repair", game, steam, answers="2")
    check("his CS:GO is changed: asked first, a no stops with the file's name", spoken(lines, "undoes any changes") and spoken(lines, "Stopped, as these") and
          spoken(lines, "weapons.txt") and ended(lines, "stopped") and any(l.startswith("END|") and l.endswith("button on") for l in lines), lines)
    check("changed CS:GO: Enter means Not now", enter_is_no(lines), lines)
    check("after a no: ours is right, only his answer is open, his CS:GO untouched", only_these_differ(broken, everything(game), ["csgo/maps/de_ours.bsp"]) and
          everything(steam.root) == theirs and never_ours())
    lines = run("repair", game, steam, answers="1", on={"STATUS|Steam is checking": lambda: steam.check(CSGO)})
    check("a yes: Steam checks its copy, then it's right", ended(lines, "finished") and content(everything(game)) == GOOD and never_ours(), lines)


def no_copy_in_steam():
    steam = Steam("e")
    game = new_place("e")
    spoil(game, "csgo/pak01_001.vpk")
    before = everything(game)
    lines = run("repair", game, steam, answers="2")
    check("no CS:GO in Steam: asked first, with the size", spoken(lines, "14.8 GB") or spoken(lines, "13.8 GB"), lines)
    check("14.8 GB download: Enter means Not now", enter_is_no(lines), lines)
    check("a no changes nothing", ended(lines, "stopped") and only_these_differ(before, everything(game), []) and never_ours(), lines)
    lines = run("repair", game, steam, answers="1", on={"STATUS|Get CS:GO from Steam": lambda: steam.install(CSGO)})
    check("a yes: Steam downloads it, the file is right, and Steam's copy may go", ended(lines, "finished") and content(everything(game)) == GOOD and
          spoken(lines, "uninstall window") and never_ours(), lines)
    nothing = Steam("e2", folder=False)
    for path in ("csgo/models/sticker.mdl", "ui/maps/dust2.png", "csgo/pak01_dir.vpk"):
        spoil(game, path)
    lines = run("repair", game, nothing)
    check("no Steam at all: pictures, sticker parts and our files need none", ended(lines, "finished") and content(everything(game)) == GOOD and
          not spoken(lines, "") and never_ours(), lines)
    spoil(game, "csgo/pak01_001.vpk")
    lines = run("repair", game, nothing, answers="2")
    check("no Steam at all, a Valve file broken: a question and a way out", spoken(lines, "Let Steam download") and ended(lines, "stopped"), lines)


def old_players_update():
    nothing = Steam("f", folder=False)
    for name, dusts in (("with", True), ("without", False)):
        game = os.path.join(WORK, "f " + name, "CSGO Project")
        old = {**RELEASE, "csgo/pak01_dir.vpk": noise("older index", 8000), "csgo/gone.txt": b"dropped"}
        put(game, {**old, **PLAYERS, **(DUSTS if dusts else {})})
        put(game, {".cs_manifest.json": update_list("9.9.8", {**old, **DUSTS}, marked=False)})
        before = everything(game)
        lines = run("update", game, nothing)
        after = everything(game)
        want = {**GOOD, **({k: sha(v) for k, v in DUSTS.items()} if dusts else {})}
        check(f"an old player's update without Steam, {name} Dust II copies", ended(lines, "finished") and content(after) == want and
              only_these_differ(before, after, ["csgo/pak01_dir.vpk", "csgo/gone.txt"]) and not spoken(lines, "") and never_ours(), lines)


def stopped_half_way():
    steam = Steam("g", CSGO)
    game = new_place("g")
    theirs = everything(steam.root)
    for path in KINDS.values():
        if path not in LEFT_OUT:
            spoil(game, path)
    Server.slow = 0.2
    lines = run("repair", game, steam, kill="Updated: ")
    Server.slow = 0
    state = content(everything(game))
    check("repair cut off half way: every finished file is whole", not ended(lines, "") and state != GOOD)
    lines = run("repair", game, steam)
    check("the next repair goes on and leaves nothing behind", ended(lines, "finished") and content(everything(game)) == GOOD and everything(steam.root) == theirs, lines)
    game = os.path.join(WORK, "g", "New", "CSGO Project")
    Server.slow = 0.2
    lines = run("install", game, steam, kill="Updated: ")
    Server.slow = 0
    lines = run("install", game, steam)
    check("an install cut off half way goes on", ended(lines, "finished") and content(everything(game)) == {k: sha(v) for k, v in RELEASE.items()} and
          everything(steam.root) == theirs and never_ours(), lines)


def valve_changed_it():
    other = {**CSGO, "csgo/pak01_001.vpk": noise("new pak", 2_600_000)}
    steam = Steam("h")
    game = os.path.join(WORK, "h", "CSGO Project")
    lines = run("install", game, steam, on={"STATUS|Get CS:GO from Steam": lambda: steam.install(other), "STATUS|Steam is checking": lambda: steam.check(other)})
    check("Valve changed CS:GO: a clear message with the file's name", ended(lines, "stopped") and spoken(lines, "CS:GO may have changed since") and
          spoken(lines, "pak01_001.vpk") and never_ours(), lines)
    check("and we hear of it", heard('"fail"', "not the one on our list"), Server.reports)
    steam.check(CSGO)
    lines = run("install", game, steam)
    check("put right later: the install goes on", ended(lines, "finished") and content(everything(game)) == {k: sha(v) for k, v in RELEASE.items()}, lines)


OFFLINE, CUT, PAUSE = "check while offline, then online.txt", "check cut off by closing Steam.txt", "install with a pause.txt"


def steam_does_not_check():
    """The real test's lines: signed out, offline, closed in the middle. The first two take a minute."""
    changed = {**CSGO, "csgo/scripts/weapons.txt": b"his own weapons"}
    line = "connection offline, then online.txt"
    cases = (("no check begins, no word why", None, "Steam didn't check CS:GO", "sign in", "Steam did not check its CS:GO", False),
             ("offline", lambda s: s.real(OFFLINE, 0, 3), "Steam is offline or signed out", "go online", "Steam did not check its CS:GO", False),
             ("closed in the middle of its check", lambda s: s.real(CUT), "Steam hadn't finished checking CS:GO", "leave Steam open",
              "Steam did not finish checking its CS:GO", True))
    for number, (name, begins, words, way_on, step, closed) in enumerate(cases):
        steam = Steam(f"k{number}", changed)
        if name == "offline":
            steam.real(line, 0, 5, "connection_log.txt")
        game = new_place(f"k{number}")
        spoil(game, "csgo/scripts/weapons.txt")
        before, theirs = everything(game), everything(steam.game)
        began = time.monotonic()
        lines = run("repair", game, steam, answers="1", closed=closed, on={"STATUS|Steam is checking": lambda: begins(steam)} if begins else None)
        took = time.monotonic() - began
        check(f"Steam {name}: says so, and what to do", ended(lines, "stopped|Check files|button on") and spoken(lines, words) and spoken(lines, way_on) and
              spoken(lines, "weapons.txt") and not spoken(lines, "may have changed since"), lines)
        check(f"Steam {name}: {'at once' if closed else 'after about a minute'}", took < 30 if closed else 58 < took < 90, [str(took)])
        check(f"Steam {name}: its own step name in our numbers", heard('"fail"', step) and
              not any("not the one on our list" in r for r in Server.reports), Server.reports)
        check(f"Steam {name}: nothing changed, nothing asked from us", only_these_differ(before, everything(game), []) and
              everything(steam.game) == theirs and never_ours(), lines)
        if name == "offline":
            # Online again, and Check files once more: Steam still has that check in hand.
            steam.real(line, 5, None, "connection_log.txt")
            def goes_on():
                put(steam.game, CSGO)
                steam.real(OFFLINE, 3)
            lines = run("repair", game, steam, answers="1", on={"LOG|Steam has a check of its copy in hand already": goes_on})
            check("Steam online again: the check it kept is waited for, and all is right", ended(lines, "finished") and content(everything(game)) == GOOD and never_ours(), lines)
    said = {}
    game = new_place("k ten")
    spoil(game, "csgo/scripts/weapons.txt")
    for language in "ar zh en fr de it pt ru es tr".split():
        steam = Steam("k " + language, changed)
        steam.real(OFFLINE, 0, 2)
        steam.real(CUT, 2)
        lines = run("repair", game, steam, answers="1", language=language, closed=True)
        said[language] = " ".join(l for l in lines if l.startswith("MESSAGE|"))
    check("closed in its check, in ten languages", len(set(said.values())) == 10 and all("weapons.txt" in t and "steam." not in t and "{1}" not in t for t in said.values()), list(said.values()))


def steam_opens_slowly():
    """Steam was closed and needs over a minute to open, or updates itself: not called offline, and asked only once."""
    changed = {**CSGO, "csgo/scripts/weapons.txt": b"his own weapons"}
    asked, already = "LOG|Asked Steam to check its CS:GO.", "LOG|Steam was asked for a check already and is still opening."
    for name, wait, before in (("Steam needs over a minute to open", 70, "0"), ("Check files again while Steam opens", 6, "1")):
        steam = Steam("o" + before, changed)
        steam.real("connection offline, then online.txt", 0, 5, "connection_log.txt")
        game = new_place("o" + before)
        spoil(game, "csgo/scripts/weapons.txt")
        def ready():
            with open(os.path.join(steam.root, "logs", "content_log.txt"), "a") as f:
                f.write(time.strftime("[%Y-%m-%d %H:%M:%S] ") + 'Loaded 13 apps from install folder "x".\n')
            steam.real("connection offline, then online.txt", 5, None, "connection_log.txt")
            time.sleep(1)
            steam.check(CSGO)
        lines = run("repair", game, steam, answers="1", on={"STATUS|Opening Steam": lambda: threading.Timer(wait, ready).start()},
                    more={"CS_TEST_STEAM_OPENED": str(int(time.time())), "CS_TEST_CHECK_ASKED_BEFORE": before})
        check(f"{name}: said so, waited for, all is right", ended(lines, "finished") and any("STATUS|Opening Steam" in l for l in lines) and
              not any("offline" in l for l in lines) and content(everything(game)) == GOOD and never_ours(), lines)
        check(f"{name}: Steam asked {'no second time' if before == '1' else 'once'}", (lines.count(asked), lines.count(already)) == ((0, 1) if before == "1" else (1, 0)), lines)


def paused_in_steam():
    steam = Steam("p")
    game = os.path.join(WORK, "p", "CSGO Project")
    note = os.path.join(steam.root, "steamapps", "appmanifest_4465480.acf")
    pause = open(os.path.join(LINES, PAUSE), encoding="utf-8").read().splitlines()
    stops = next(i for i, l in enumerate(pause) if "update canceled" in l)
    resumes = next(i for i, l in enumerate(pause) if i > stops and "Update Running" in l and "state changed" in l)
    def loading():
        put(steam.root, {"steamapps/appmanifest_4465480.acf": b'"AppState"\n{\n"appid" "4465480"\n"StateFlags" "1026"\n"installdir" "csgo legacy"\n"BytesToDownload" "14783871008"\n}\n'})
        steam.real(PAUSE, 0, resumes)
    def resume():
        steam.real(PAUSE, resumes)
        os.remove(note)
        steam.install(CSGO)
    lines = run("install", game, steam, on={"STATUS|Get CS:GO from Steam": loading, "STATUS|Steam has paused the download": resume})
    check("paused in Steam (the real lines): says paused and Resume, never the queue", any("STATUS|Steam has paused the download" in l and "press Resume, or close your game" in l for l in lines) and
          not any("queue" in l for l in lines), lines)
    check("after Resume the install goes on by itself", ended(lines, "finished") and content(everything(game)) == {k: sha(v) for k, v in RELEASE.items()}, lines)


def steams_copy_may_go():
    """Our explanation comes first. Steam's own window, which covers ours, only after the player's press."""
    asked = "LOG|Asked Steam to uninstall its CS:GO."
    for answer, name in (("1", "yes"), ("2", "Not now")):
        steam = Steam("u" + answer)
        game = os.path.join(WORK, "u" + answer, "CSGO Project")
        lines = run("install", game, steam, answers=answer, on={"STATUS|Get CS:GO from Steam": lambda: steam.install(CSGO)})
        question = [i for i, l in enumerate(lines) if l.startswith("QUESTION|") and "keeps working" in l]
        press = [i for i, l in enumerate(lines) if l == asked]
        check(f"Steam's copy may go, {name}: one question, and Steam is {'asked after it' if answer == '1' else 'not asked'}", len(question) == 1 and ended(lines, "finished") and
              (len(press) == 1 and press[0] > question[0] if answer == "1" else not press), lines)
        check(f"Steam's copy may go, {name}: no other window of ours to press away", len([l for l in lines if l.startswith(("QUESTION|", "MESSAGE|"))]) == 1, lines)


def the_game_writes_a_file_again():
    path = "csgo/modelsounds.cache"
    ours, written = (open(os.path.join(HERE, "game_rewrites", name), "rb").read() for name in ("modelsounds as we ship it.cache", "modelsounds after the game wrote it.cache"))
    release = {**RELEASE, path: ours}
    publish(update_list("9.9.9", {**release, **DUSTS}), release, CSGO, DUSTS)
    steam = Steam("m", CSGO)
    game = new_place("m", [{path: ours, ".cs_manifest.json": update_list("9.9.9", {**release, **DUSTS})}])
    fetched = lambda: [a for a in Server.asked if a.startswith("/files/")]
    put(game, {path: written})
    before = everything(game)
    for turn in ("the first", "the second"):
        lines = run("repair", game, steam)
        check(f"written again by the game, {turn} Check files: left alone, nothing fetched", ended(lines, "finished") and only_these_differ(before, everything(game), []) and not fetched(), lines)
    for name, data in (("missing", None), ("empty", b""), ("cut short", written[:-50]), ("full of zeros", bytes(len(written)))):
        put(game, {path: data or b""})
        if data is None:
            os.remove(os.path.join(game, path))
        lines = run("repair", game, steam)
        check(f"that file {name}: put right", ended(lines, "finished") and everything(game)[path][0] == sha(ours) and len(fetched()) == 1, lines)
    newer = {**release, path: written}
    put(game, {path: ours})
    publish(update_list("9.9.10", {**newer, **DUSTS}), newer, CSGO, DUSTS)
    lines = run("update", game, steam)
    check("our own newer one still arrives with an update", ended(lines, "finished") and everything(game)[path][0] == sha(written), lines)
    put(game, {path: ours, ".cs_manifest.json": update_list("9.9.9", {**release, **DUSTS})})
    lines = run("repair", game, steam)
    check("and with Check files", ended(lines, "finished") and everything(game)[path][0] == sha(written), lines)
    normal()


def button_after_a_stop():
    steam = Steam("l", {**CSGO, "csgo/scripts/weapons.txt": b"his own weapons"})
    game = new_place("l")
    spoil(game, "csgo/scripts/weapons.txt")
    lines = run("repair,button", game, steam, answers="2,1", on={"STATUS|Steam is checking": lambda: steam.check(CSGO)})
    ends = [l for l in lines if l.startswith("END|")]
    check('a stopped Repair: the main button says "Check files" and is on', ends[:1] == ["END|stopped|Check files|button on"] and
          "SUMMARY|The check did not finish" in lines, lines)
    check("pressing it checks again and puts the file right", len(ends) == 2 and ends[1].startswith("END|finished|Play") and
          len([l for l in lines if l.startswith("QUESTION|")]) == 2 and content(everything(game)) == GOOD and never_ours(), lines)


def enter_in_the_windows():
    """The windows themselves need a screen, so this reads which button they give to the Enter key."""
    src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src")
    ui, other, removal = (re.sub(r"\s+", " ", open(os.path.join(src, name), encoding="utf-8").read()) for name in ("ui.cpp", "app_other_way.cpp", "app_steam_removal.cpp"))
    check("the window gives Enter the button it is told", "config.nDefaultButton = enter;" in ui)
    check("a question's Enter is its careful choice", "TD_INFORMATION_ICON, m.choices, false, m.safe);" in ui)
    check("Close them for me: Enter closes nothing", '{{201, tr("open.close_them")}}, true, IDCLOSE);' in ui)
    check("Uninstall: Enter removes nothing", '{{301, tr("uninstall.remove")}}, true, IDCLOSE) == 301' in ui)
    check("still waiting for Steam: Enter keeps waiting", '{other_way::GetHelp, tr("dialog.open_discord")}}, other_way::Wait);' in other)
    check("every yes or no question: Enter is the no", "ask(text, {{1, yes}, {2, no}}, 2);" in other)
    check("removing CS:GO from Steam: Enter leaves it there", '{{1, tr("steam.remove_yes")}, {2, tr("valve.not_now")}}; m.safe = 2;' in removal)


def list_not_marked():
    steam = Steam("i", CSGO)
    game = new_place("i")
    spoil(game, "csgo/pak01_001.vpk")
    before = everything(game)
    publish(update_list("9.9.9", RELEASE, marked=False), RELEASE, CSGO)
    lines = run("repair", game, steam)
    check("a list without marks: a clear message, nothing fetched", ended(lines, "stopped") and spoken(lines, "isn't ready at our end") and
          only_these_differ(before, everything(game), []) and not [a for a in Server.asked if a.startswith("/files/")], lines)
    normal()


def ten_languages():
    steam = Steam("j", {**CSGO, "csgo/scripts/weapons.txt": b"his own"})
    game = new_place("j")
    spoil(game, "csgo/scripts/weapons.txt")
    said = {}
    for language in "ar zh en fr de it pt ru es tr".split():
        lines = run("repair", game, steam, answers="2", language=language)
        said[language] = " ".join(l for l in lines if l.startswith(("QUESTION|", "MESSAGE|")))
        if "valve." in said[language] or "{1}" in said[language] or "weapons.txt" not in said[language]:
            said[language] = said["en"]
    check("the question and the stop in ten languages", len(set(said.values())) == 10, list(said.values()))


threading.Thread(target=Threads(("127.0.0.1", PORT), Server).serve_forever, daemon=True).start()
normal()
for part in (install_players_own, install_by_steam, repair_each, players_copy_wrong_too, no_copy_in_steam, old_players_update, stopped_half_way,
             valve_changed_it, steam_does_not_check, steam_opens_slowly, paused_in_steam, steams_copy_may_go, the_game_writes_a_file_again, button_after_a_stop, enter_in_the_windows, list_not_marked, ten_languages):
    if ONLY in part.__name__:
        print("-- " + part.__name__.replace("_", " "), flush=True)
        part()
shutil.rmtree(WORK, ignore_errors=True)
with winreg.OpenKey(winreg.HKEY_CURRENT_USER, "Software") as software:  # of the runs that were cut off
    names = [winreg.EnumKey(software, i) for i in range(winreg.QueryInfoKey(software)[0])]
for name in names:
    if name.startswith("CS installer checks "):
        subprocess.run(["reg", "delete", "HKCU\\Software\\" + name, "/f"], stdout=subprocess.DEVNULL, creationflags=0x08000000)
print("ALL GOOD" if not failed else f"{len(failed)} WENT WRONG")
sys.exit(1 if failed else 0)
