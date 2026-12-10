#!/usr/bin/env python3
"""
Host test for src/ntfs_core.c.

Builds real NTFS images with mkntfs, fills them through ntfs-3g (fragmented
files, sparse files, huge directories, unicode names, deep paths ...), then
extracts every file with scripts/ntfs_host_tool (which only uses ntfs_core.c)
and compares the result with the tree ntfs-3g sees.

Needs a Linux host with: gcc, ntfs-3g (mkntfs), root (for mounting).
  wsl -u root python3 scripts/test_ntfs_core_host.py [--keep] [name ...]
"""
import hashlib
import os
import random
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(HERE), "src")
WORK = tempfile.mkdtemp(prefix="ntfs_test_")
TOOL = os.path.join(WORK, "ntfs_host_tool")

# name, cluster bytes, logical sector, image MiB, extra tool env
CONFIGS = [
    ("c4k_s512",   4096,  512,  400, {}),
    ("c64k_s512",  65536, 512,  400, {}),
    ("c512_s512",  512,   512,  200, {}),
    ("c4k_s4k",    4096,  4096, 400, {"NTFS_STRICT_SECTOR": "4096"}),
    ("c64k_s4k",   65536, 4096, 400, {"NTFS_STRICT_SECTOR": "4096"}),
]

UNICODE_NAMES = [
    "Türkçe şğıİöüç ŞĞİ.txt",
    "日本語のファイル名.txt",
    "한국어 파일.txt",
    "Привет мир.txt",
    "emoji 😀🎮.txt",
    "ÅÄÖ åäö.txt",
    "with space and (parens) [brackets] #hash %percent &amp.txt",
    "ends with dot..txt",
    "UPPER.TXT",
    "MiXeD cAsE.TxT",
]


def sh(cmd, **kw):
    return subprocess.run(cmd, shell=True, check=True, **kw)


def build_tool():
    sh(
        f"gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined "
        f"-fno-sanitize-recover=undefined -DNTFS_TEST_STRICT_ALIGN "
        f"-I{SRC} -o {TOOL} {HERE}/ntfs_host_tool.c {SRC}/ntfs_core.c"
    )


def rnd_bytes(n, seed):
    r = random.Random(seed)
    out = bytearray()
    while len(out) < n:
        out += r.randbytes(min(65536, n - len(out)))
    return bytes(out)


def populate(mnt, cfg_name):
    r = random.Random(1234)

    # small / resident / boundary sizes
    os.makedirs(f"{mnt}/small")
    for i, sz in enumerate([0, 1, 10, 100, 500, 700, 900, 1000, 1024, 1500,
                            4095, 4096, 4097, 8192, 65535, 65536, 65537, 100000]):
        with open(f"{mnt}/small/f{i:02d}_{sz}.bin", "wb") as f:
            f.write(rnd_bytes(sz, i))

    # big files
    os.makedirs(f"{mnt}/big")
    for name, sz in [("a.bin", 30 * 1024 * 1024 + 123), ("b.bin", 7 * 1024 * 1024 + 13)]:
        with open(f"{mnt}/big/{name}", "wb") as f:
            f.write(rnd_bytes(sz, hash(name) & 0xFFFF))

    # fragmentation: two files grown alternately in tiny pieces
    os.makedirs(f"{mnt}/frag")
    fa = open(f"{mnt}/frag/a.bin", "wb")
    fb = open(f"{mnt}/frag/b.bin", "wb")
    for i in range(1500):
        fa.write(rnd_bytes(4096 + (i % 7) * 512, i))
        fa.flush()
        os.fsync(fa.fileno())
        fb.write(rnd_bytes(4096 + (i % 5) * 512, 9000 + i))
        fb.flush()
        os.fsync(fb.fileno())
    fa.close()
    fb.close()

    # heavily fragmented via many small files deleted in between
    os.makedirs(f"{mnt}/frag2/tmp")
    for i in range(1200):
        with open(f"{mnt}/frag2/tmp/t{i}", "wb") as f:
            f.write(b"x" * 3000)
    with open(f"{mnt}/frag2/big.bin", "wb") as f:
        for i in range(1200):
            f.write(rnd_bytes(5000, 20000 + i))
            f.flush()
            if i % 3 == 0:
                try:
                    os.remove(f"{mnt}/frag2/tmp/t{i}")
                except FileNotFoundError:
                    pass

    # sparse file
    with open(f"{mnt}/sparse.bin", "wb") as f:
        f.truncate(200 * 1024 * 1024)
        f.seek(100 * 1024 * 1024)
        f.write(b"MIDDLE" * 1000)
        f.seek(150 * 1024 * 1024 + 12345)
        f.write(b"TAIL" * 5000)

    # large directory with churn (stale INDX blocks must not appear)
    os.makedirs(f"{mnt}/many")
    n = 6000 if cfg_name != "c512_s512" else 3000
    for i in range(n):
        with open(f"{mnt}/many/file_{i:06d}_{'x' * 40}.dat", "wb") as f:
            f.write(b"%d" % i)
    for i in range(0, n, 3):
        os.remove(f"{mnt}/many/file_{i:06d}_{'x' * 40}.dat")
    for i in range(n, n + 700):
        with open(f"{mnt}/many/NEW_{i:06d}_{'y' * 30}.dat", "wb") as f:
            f.write(b"n%d" % i)

    # unicode names
    os.makedirs(f"{mnt}/uni")
    for i, nm in enumerate(UNICODE_NAMES):
        with open(f"{mnt}/uni/{nm}", "wb") as f:
            f.write(rnd_bytes(100 + i * 1000, 500 + i))
    with open(f"{mnt}/uni/{'あ' * 80}.txt", "wb") as f:       # 84 UTF-16 units
        f.write(b"long cjk name")
    with open(f"{mnt}/uni/{'a' * 251}.txt", "wb") as f:       # 255 units ASCII
        f.write(b"long ascii name")

    # deep path
    p = f"{mnt}/deep"
    for i in range(25):
        p += f"/level{i:02d}"
    os.makedirs(p)
    with open(f"{p}/bottom.txt", "wb") as f:
        f.write(b"bottom")

    # read-only / hidden attribute files are ordinary for the parser
    with open(f"{mnt}/readme.txt", "w") as f:
        f.write("hello\n" * 100)


def manifest(root):
    out = {}
    for d, dirs, files in os.walk(root):
        for x in dirs:
            out[os.path.relpath(os.path.join(d, x), root) + "/"] = None
        for x in files:
            p = os.path.join(d, x)
            h = hashlib.sha256()
            with open(p, "rb") as f:
                for chunk in iter(lambda: f.read(1 << 20), b""):
                    h.update(chunk)
            out[os.path.relpath(p, root)] = (os.path.getsize(p), h.hexdigest())
    return out


def run_config(cfg, keep):
    name, clus, sector, mib, env = cfg
    d = os.path.join(WORK, name)
    os.makedirs(d)
    img, mnt, out = f"{d}/img", f"{d}/mnt", f"{d}/out"
    os.makedirs(mnt)
    with open(img, "wb") as f:
        f.truncate(mib * 1024 * 1024)
    sh(f"mkntfs -F -Q -q -c {clus} -s {sector} -L T_{name} {img}",
       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    sh(f"ntfs-3g -o rw,noatime {img} {mnt}")
    try:
        populate(mnt, name)
        sh("sync")
        ref = manifest(mnt)
    finally:
        sh(f"umount {mnt} 2>/dev/null || fusermount -u {mnt}", stderr=subprocess.DEVNULL)

    e = dict(os.environ)
    e.update(env)
    r = subprocess.run([TOOL, "extract", img, out], env=e,
                       capture_output=True, text=True)
    print(f"[{name}] {r.stdout.strip()} rc={r.returncode}")
    if r.stderr.strip():
        print(r.stderr.strip()[-2000:])
    got = manifest(out)
    ok = True
    missing = sorted(set(ref) - set(got))
    extra = sorted(set(got) - set(ref))
    # system-only directories ntfs-3g hides may legitimately exist on disk
    extra = [x for x in extra if not x.startswith("$") and "System Volume" not in x]
    bad = [k for k in ref if k in got and ref[k] != got[k]]
    if missing:
        ok = False
        print(f"[{name}] MISSING {len(missing)}: {missing[:5]}")
    if extra:
        ok = False
        print(f"[{name}] EXTRA {len(extra)}: {extra[:5]}")
    if bad:
        ok = False
        print(f"[{name}] CONTENT MISMATCH {len(bad)}: {bad[:5]}")
    if r.returncode != 0:
        ok = False

    # case-insensitive lookup + cat
    for path, want in [
        ("/UNI/UPPER.txt", None),
        ("/uni/mixed CASE.txt", None),
        ("/DEEP/" + "/".join(f"LEVEL{i:02d}" for i in range(25)) + "/BOTTOM.TXT", b"bottom"),
        ("/readme.TXT", b"hello\n" * 100),
        ("/small/f00_0.bin", b""),
    ]:
        c = subprocess.run([TOOL, "cat", img, path], env=e, capture_output=True)
        if c.returncode != 0 or (want is not None and c.stdout != want):
            ok = False
            print(f"[{name}] LOOKUP FAIL {path}: rc={c.returncode} {c.stderr[-200:]}")
    # '..' and missing paths are errors, not crashes
    for path in ["/nope", "/small/../small", "/small/f00_0.bin/x"]:
        c = subprocess.run([TOOL, "cat", img, path], env=e, capture_output=True)
        if c.returncode == 0:
            ok = False
            print(f"[{name}] expected failure for {path}")

    inf = subprocess.run([TOOL, "info", img], env=e, capture_output=True, text=True)
    print(f"[{name}] {inf.stdout.strip()}")
    print(f"[{name}] {'PASS' if ok else 'FAIL'}  ({len(ref)} entries compared)")
    if not keep:
        shutil.rmtree(d, ignore_errors=True)
    return ok


def test_fragmentation(keep):
    """Force thousands of runs ($ATTRIBUTE_LIST + extension MFT records)."""
    name = "frag"
    d = os.path.join(WORK, name)
    os.makedirs(d)
    img, mnt, out = f"{d}/img", f"{d}/mnt", f"{d}/out"
    os.makedirs(mnt)
    with open(img, "wb") as f:
        f.truncate(96 * 1024 * 1024)
    sh(f"mkntfs -F -Q -q -c 4096 -L FRAG {img}", stdout=subprocess.DEVNULL,
       stderr=subprocess.DEVNULL)
    sh(f"ntfs-3g -o rw,noatime {img} {mnt}")
    try:
        os.makedirs(f"{mnt}/fill")
        n = 0
        # 4096-byte files: one cluster each, so free clusters end up scattered
        while True:
            try:
                with open(f"{mnt}/fill/f{n:06d}", "wb") as f:
                    f.write(b"\xAA" * 4096)
            except OSError:
                break
            n += 1
            if n >= 16000:
                break
        sh("sync")
        for i in range(0, n, 2):
            os.remove(f"{mnt}/fill/f{i:06d}")
        sh("sync")
        os.makedirs(f"{mnt}/frag")
        # one big write: the allocator must take every scattered 1-cluster hole
        want = 30 * 1024 * 1024
        while want > 1024 * 1024:
            try:
                with open(f"{mnt}/frag/big.bin", "wb") as f:
                    f.write(rnd_bytes(want, 77))
                break
            except OSError:
                os.remove(f"{mnt}/frag/big.bin")
                want -= 2 * 1024 * 1024
        ref = manifest(mnt)
    finally:
        sh(f"umount {mnt} 2>/dev/null || fusermount -u {mnt}", stderr=subprocess.DEVNULL)

    r = subprocess.run([TOOL, "extract", img, out], capture_output=True, text=True)
    st = subprocess.run([TOOL, "stat", img, "/frag/big.bin"], capture_output=True,
                        text=True)
    print(f"[{name}] {r.stdout.strip()} stat: {st.stdout.strip()}")
    got = manifest(out)
    missing = sorted(set(ref) - set(got))
    bad = [k for k in ref if k in got and ref[k] != got[k]]
    runs = 0
    try:
        runs = int(st.stdout.split("runs=")[1])
    except Exception:
        pass
    ok = r.returncode == 0 and not missing and not bad and runs > 200
    print(f"[{name}] {'PASS' if ok else 'FAIL'} entries={len(ref)} missing={len(missing)} "
          f"bad={len(bad)} runs={runs}")
    if not keep:
        shutil.rmtree(d, ignore_errors=True)
    return ok


def test_fuzz(keep, rounds=int(os.environ.get("FUZZ_ROUNDS", "400"))):
    """Corrupt metadata at random: the parser may fail, but never crash/hang."""
    name = "fuzz"
    d = os.path.join(WORK, name)
    os.makedirs(d)
    img, mnt = f"{d}/img", f"{d}/mnt"
    os.makedirs(mnt)
    with open(img, "wb") as f:
        f.truncate(48 * 1024 * 1024)
    sh(f"mkntfs -F -Q -q -c 4096 -L FUZZ {img}", stdout=subprocess.DEVNULL,
       stderr=subprocess.DEVNULL)
    sh(f"ntfs-3g -o rw,noatime {img} {mnt}")
    try:
        os.makedirs(f"{mnt}/d1/d2")
        for i in range(400):
            with open(f"{mnt}/d1/file_{i:04d}_{'n' * 60}.txt", "wb") as f:
                f.write(rnd_bytes(i * 37 % 9000, i))
        with open(f"{mnt}/d1/d2/big.bin", "wb") as f:
            f.write(rnd_bytes(3 * 1024 * 1024, 5))
        with open(f"{mnt}/sparse", "wb") as f:
            f.truncate(30 * 1024 * 1024)
            f.seek(1000)
            f.write(b"x")
    finally:
        sh(f"umount {mnt} 2>/dev/null || fusermount -u {mnt}", stderr=subprocess.DEVNULL)

    base = open(img, "rb").read()
    rng = random.Random(4242)
    bad = 0
    ok_runs = 0
    for it in range(rounds):
        buf = bytearray(base)
        for _ in range(rng.randint(1, 40)):
            # concentrate on the metadata area (MFT + indexes near the start)
            pos = rng.randint(0, min(len(buf) - 1, 12 * 1024 * 1024))
            buf[pos] = rng.randint(0, 255)
        mut = f"{d}/mut.img"
        with open(mut, "wb") as f:
            f.write(buf)
        out = f"{d}/out"
        shutil.rmtree(out, ignore_errors=True)
        try:
            r = subprocess.run([TOOL, "extract", mut, out], capture_output=True,
                               text=True, timeout=60)
        except subprocess.TimeoutExpired:
            print(f"[fuzz] HANG at round {it}")
            bad += 1
            continue
        crashed = (r.returncode not in (0, 1)) or "Sanitizer" in r.stderr \
            or "runtime error" in r.stderr
        if crashed:
            bad += 1
            keepf = f"{WORK}/crash_{it}.img"
            shutil.copy(mut, keepf)
            print(f"[fuzz] CRASH round {it} rc={r.returncode}: {r.stderr[-600:]}")
        else:
            ok_runs += 1
    print(f"[fuzz] {rounds} rounds, crashes={bad}, clean={ok_runs}")
    if not keep and bad == 0:
        shutil.rmtree(d, ignore_errors=True)
    return bad == 0


def test_partitions(keep):
    """MBR and GPT wrappers around an NTFS image must be found and mountable."""
    d = os.path.join(WORK, "parts")
    os.makedirs(d)
    ntfs = f"{d}/ntfs.img"
    with open(ntfs, "wb") as f:
        f.truncate(64 * 1024 * 1024)
    sh(f"mkntfs -F -Q -q -L PART {ntfs}", stdout=subprocess.DEVNULL,
       stderr=subprocess.DEVNULL)
    mnt = f"{d}/mnt"
    os.makedirs(mnt)
    sh(f"ntfs-3g {ntfs} {mnt}")
    with open(f"{mnt}/hello.txt", "w") as f:
        f.write("in partition\n")
    sh(f"umount {mnt} 2>/dev/null || fusermount -u {mnt}", stderr=subprocess.DEVNULL)

    ok = True
    for scheme in ("msdos", "gpt"):
        disk = f"{d}/{scheme}.img"
        with open(disk, "wb") as f:
            f.truncate(80 * 1024 * 1024)
        sh(f"parted -s {disk} mklabel {scheme} mkpart primary ntfs 1MiB 70MiB",
           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        start = 1024 * 1024
        sh(f"dd if={ntfs} of={disk} bs=1M seek=1 conv=notrunc status=none")
        p = subprocess.run([TOOL, "parts", disk], capture_output=True, text=True)
        lines = p.stdout.split()
        found = len(lines) >= 2 and int(lines[0]) == start
        if scheme == "msdos":
            # parted does not set the NTFS id automatically via mkpart on msdos
            pass
        c = subprocess.run([TOOL, "cat", disk, "/hello.txt", str(start)],
                           capture_output=True)
        good = found and c.returncode == 0 and c.stdout == b"in partition\n"
        print(f"[parts/{scheme}] partitions={p.stdout.split()} cat_rc={c.returncode} "
              f"{'PASS' if good else 'FAIL'}")
        ok &= good
    if not keep:
        shutil.rmtree(d, ignore_errors=True)
    return ok


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    keep = "--keep" in sys.argv
    build_tool()
    results = []
    for cfg in CONFIGS:
        if args and cfg[0] not in args:
            continue
        results.append(run_config(cfg, keep))
    if not args or "frag" in args:
        results.append(test_fragmentation(keep))
    if not args or "parts" in args:
        results.append(test_partitions(keep))
    if not args or "fuzz" in args:
        results.append(test_fuzz(keep))
    print("ALL PASS" if all(results) else "SOME FAILED")
    if not keep:
        shutil.rmtree(WORK, ignore_errors=True)
    else:
        print("kept:", WORK)
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())


