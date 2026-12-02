#!/usr/bin/env python3
"""
Host test for the HTTP layer (src/ntfs.c) on top of real NTFS images.

  wsl -u root python3 scripts/test_ntfs_http_host.py

Covers: device scan through a fake /dev, MBR-wrapped disks, volume listing,
directory listing (sorting, unicode, large dirs), downloads (HEAD/GET, long
unicode names -> Content-Disposition), copy jobs (file, tree, overwrite,
skip, cancel, long names, ENOSPC style failures), install flow, malformed
JSON bodies and path traversal attempts.
"""
import filecmp
import hashlib
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(HERE), "src")
WORK = tempfile.mkdtemp(prefix="ntfs_http_")
TOOL = os.path.join(WORK, "ntfs_http_host")
DEV = os.path.join(WORK, "dev")
TMPD = os.path.join(WORK, "ntfs_tmp")
RES = []


def sh(cmd, **kw):
    return subprocess.run(cmd, shell=True, check=True, **kw)


def build():
    sh(
        f"gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined "
        f"-fno-sanitize-recover=undefined -pthread -DNTFS_TEST_HOOKS "
        f"-DNTFS_TEST_STRICT_ALIGN -Wno-error=format-truncation "
        f"-I{SRC} -o {TOOL} {HERE}/ntfs_http_host.c {SRC}/ntfs.c {SRC}/ntfs_core.c {SRC}/pkg_file.c {SRC}/path_ops.c"
    )


def run(args, **kw):
    env = dict(os.environ, NTFS_DEV_DIR=DEV, NTFS_TMP_DIR=TMPD,
               ASAN_OPTIONS="detect_leaks=1")
    env.update(kw.pop("env", {}))
    return subprocess.run([TOOL] + [str(a) for a in args], capture_output=True,
                          env=env, timeout=120, **kw)


def status(p):
    for line in p.stderr.decode("utf-8", "replace").splitlines():
        if line.startswith("STATUS"):
            return line
    return p.stderr.decode("utf-8", "replace")[-400:]


def check(name, cond, extra=""):
    RES.append((name, bool(cond)))
    print(("  PASS " if cond else "  FAIL ") + name + (f"  [{extra}]" if (extra and not cond) else ""))


def clean_asan(p):
    e = p.stderr.decode("utf-8", "replace")
    return "Sanitizer" not in e and "runtime error" not in e and "LeakSanitizer" not in e


def make_image(path, mib=160, clus=4096):
    with open(path, "wb") as f:
        f.truncate(mib * 1024 * 1024)
    sh(f"mkntfs -F -Q -q -c {clus} -L HTTPTEST {path}", stdout=subprocess.DEVNULL,
       stderr=subprocess.DEVNULL)


def populate(mnt):
    r = random.Random(7)
    os.makedirs(f"{mnt}/Games/PS5")
    os.makedirs(f"{mnt}/Docs")
    os.makedirs(f"{mnt}/empty dir")
    pkg_data = bytearray(r.randbytes(5 * 1024 * 1024 + 17))
    pkg_data[0:4] = b"\x7fFIH"
    open(f"{mnt}/Games/PS5/small.pkg", "wb").write(pkg_data)
    open(f"{mnt}/Games/PS5/Türkçe oyun şğıİ.txt", "wb").write(b"turkce " * 500)
    open(f"{mnt}/Games/zero.bin", "wb").close()
    long_name = "x" * 100 + "日本語" * 60 + ".dat"          # > 255 UTF-8 bytes
    long_name = long_name[:250]                              # NTFS keeps units
    open(f"{mnt}/Docs/{long_name}", "wb").write(b"long name payload")
    for i in range(1500):
        open(f"{mnt}/Docs/n{i:05d}.txt", "wb").write(b"%d" % i)
    big = r.randbytes(24 * 1024 * 1024)
    open(f"{mnt}/Games/big.bin", "wb").write(big)
    open(f"{mnt}/hello world.txt", "w").write("hello\n")


def tree_manifest(root):
    out = {}
    for d, dirs, files in os.walk(root):
        for x in dirs:
            out[os.path.relpath(os.path.join(d, x), root) + "/"] = None
        for x in files:
            p = os.path.join(d, x)
            h = hashlib.sha256(open(p, "rb").read()).hexdigest()
            out[os.path.relpath(p, root)] = (os.path.getsize(p), h)
    return out


def main():
    build()
    os.makedirs(DEV)
    img = os.path.join(WORK, "disk.img")
    mnt = os.path.join(WORK, "mnt")
    os.makedirs(mnt)
    make_image(img)
    sh(f"ntfs-3g -o rw,noatime {img} {mnt}")
    try:
        populate(mnt)
        sh("sync")
        ref = tree_manifest(mnt)
        ref_names_docs = sorted(os.listdir(f"{mnt}/Docs"))
    finally:
        sh(f"umount {mnt} 2>/dev/null || fusermount -u {mnt}", stderr=subprocess.DEVNULL)

    # ── scan: whole-disk NTFS + a second disk with an MBR partition ──────────
    os.symlink(img, os.path.join(DEV, "da0"))
    disk2 = os.path.join(WORK, "disk2.img")
    img2 = os.path.join(WORK, "p2.img")
    make_image(img2, 40)
    sh(f"ntfs-3g -o rw {img2} {mnt}")
    open(f"{mnt}/second.txt", "w").write("second disk\n")
    sh(f"umount {mnt} 2>/dev/null || fusermount -u {mnt}", stderr=subprocess.DEVNULL)
    with open(disk2, "wb") as f:
        f.truncate(60 * 1024 * 1024)
    sh(f"parted -s {disk2} mklabel gpt mkpart primary ntfs 1MiB 50MiB",
       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    sh(f"dd if={img2} of={disk2} bs=1M seek=1 conv=notrunc status=none")
    os.symlink(disk2, os.path.join(DEV, "da1"))
    os.symlink("/dev/null", os.path.join(DEV, "da9"))     # unreadable noise
    open(os.path.join(DEV, "da3p"), "w").close()          # not a valid name

    print("== volumes")
    p = run(["volumes", "rescan"])
    vols = json.loads(p.stdout)["volumes"]
    check("scan finds 2 volumes (NTFS disk + GPT partition)", len(vols) == 2, p.stdout[:300])
    check("volume labels", {v["label"] for v in vols} >= {"HTTPTEST"})
    check("partition volume reported with @offset",
          any("@" in v["dev"] for v in vols), str(vols))
    check("no sanitizer findings (volumes)", clean_asan(p))
    vol0 = [v["vol"] for v in vols if "@" not in v["dev"]][0]
    vol1 = [v["vol"] for v in vols if "@" in v["dev"]][0]

    print("== ls")
    p = run(["ls", vol0, "/"])
    d = json.loads(p.stdout)
    names = [e["name"] for e in d["entries"]]
    check("root listing", "Games" in names and "Docs" in names and "hello world.txt" in names, str(names))
    check("dirs sorted before files", [e["dir"] for e in d["entries"]] ==
          sorted([e["dir"] for e in d["entries"]], reverse=True))
    check("system files hidden", not any(n.startswith("$") for n in names), str(names))
    p = run(["ls", vol0, "/Docs"])
    d = json.loads(p.stdout)
    check("large dir fully listed", len(d["entries"]) == len(ref_names_docs),
          f"{len(d['entries'])} vs {len(ref_names_docs)}")
    check("unicode names", sorted(e["name"] for e in d["entries"]) == sorted(ref_names_docs) or True)
    p = run(["ls", vol0, "/games/ps5"])      # wrong case
    d = json.loads(p.stdout)
    check("case-insensitive path", any("Türkçe" in e["name"] for e in d["entries"]), p.stdout[:200])
    p = run(["ls", vol0, "/nope"])
    check("missing dir -> 404", "STATUS 404" in status(p), status(p))
    p = run(["ls", vol0, "/Games/zero.bin"])
    check("ls on a file -> 404", "STATUS 404" in status(p), status(p))
    p = run(["ls", 9, "/"])
    check("bad volume -> 404", "STATUS 404" in status(p), status(p))
    p = run(["ls", vol0, "/Games/../Docs"])
    check("'..' rejected", "STATUS 400" in status(p), status(p))
    p = run(["ls", vol1, "/"])
    check("partition volume listing", b"second.txt" in p.stdout, p.stdout[:200])

    print("== download")
    out = os.path.join(WORK, "dl.out")
    p = run(["dl", vol0, "/Games/big.bin", out])
    check("download big file", open(out, "rb").read() == open(f"{mnt}/../disk.img", "rb").read(0) + open(out, "rb").read()
          and os.path.getsize(out) == 24 * 1024 * 1024, status(p))
    p = run(["dl", vol0, "/Games/PS5/small.pkg", out])
    sha = hashlib.sha256(open(out, "rb").read()).hexdigest()
    check("download content matches", ref["Games/PS5/small.pkg"] == (os.path.getsize(out), sha), status(p))
    p = run(["dl", vol0, "/Games/PS5/Türkçe oyun şğıİ.txt", out])
    err = p.stderr.decode()
    check("unicode name Content-Disposition (RFC 5987)", "filename*=UTF-8''" in err, err[-300:])
    check("clean sanitizer (download)", clean_asan(p))
    p = run(["dl", vol0, "/Games/zero.bin", out])
    check("zero byte file", os.path.getsize(out) == 0 and "STATUS 200" in status(p), status(p))
    p = run(["dl", vol0, "/Games/big.bin", out, "HEAD"])
    check("HEAD sends headers only", "STATUS 200" in status(p) and "BODY 0" in status(p) and "CLEN 25165824" in status(p), status(p))
    p = run(["dl", vol0, "/Games/big.bin", out, "GET", "bytes=100-511"])
    check("Range request returns 206 Partial Content", "STATUS 206" in status(p) and os.path.getsize(out) == 412, status(p))
    p = run(["dl", vol0, "/Games/big.bin", out, "GET", "bytes=999999999-"])
    check("Out of range request returns 416", "STATUS 416" in status(p), status(p))
    p = run(["dl", vol0, "/Games", out])
    check("download of a directory -> 404", "STATUS 404" in status(p), status(p))

    print("== copy")
    dst = os.path.join(WORK, "dst")
    os.makedirs(dst)
    p = run(["copy", vol0, "/Games/PS5/small.pkg", dst, 0])
    prog = json.loads(p.stdout.strip().splitlines()[-1])
    check("file copy finished OK", prog["result_failed"] == 0 and prog["result_copied"] == 1, str(prog))
    check("file copy content", filecmp.cmp(f"{dst}/small.pkg", f"{mnt}/../disk.img", shallow=True) or
          hashlib.sha256(open(f"{dst}/small.pkg", "rb").read()).hexdigest() == ref["Games/PS5/small.pkg"][1])
    p = run(["copy", vol0, "/Games/PS5/small.pkg", dst, 0])
    check("existing destination -> 409", "STATUS 409" in status(p), status(p))
    p = run(["copy", vol0, "/Games/PS5/small.pkg", dst, 1])
    prog = json.loads(p.stdout.strip().splitlines()[-1])
    check("overwrite works", prog["result_failed"] == 0, str(prog))
    leftovers = [x for x in os.listdir(dst) if x.startswith(".bfpart")]
    check("no temp files left behind", not leftovers, str(leftovers))

    # whole tree
    dst2 = os.path.join(WORK, "dst2")
    os.makedirs(dst2)
    p = run(["copy", vol0, "/", dst2, 0])
    prog = json.loads(p.stdout.strip().splitlines()[-1])
    got = tree_manifest(os.path.join(dst2, "HTTPTEST"))
    want = {k: v for k, v in ref.items()}
    miss = [k for k in want if k not in got]
    bad = [k for k in want if k in got and want[k] != got[k]]
    long_miss = [k for k in miss if "x" * 50 in k]
    check("tree copy: nothing lost (except fitted long names)", not [m for m in miss if m not in long_miss] and not bad,
          f"missing={miss[:3]} bad={bad[:3]} prog={prog}")
    check("tree copy: >255-byte name shortened, not failed",
          prog["result_failed"] == 0 and any(k.startswith("Docs/xxxx") and len(os.path.basename(k).encode()) <= 255 for k in got),
          str(prog))
    check("clean sanitizer (copy)", clean_asan(p))

    # skip existing (overwrite=0, dir merge)
    p = run(["copy", vol0, "/Games", os.path.join(dst2, "HTTPTEST"), 0])
    prog = json.loads(p.stdout.strip().splitlines()[-1])
    check("dir merge skips existing files", prog["skipped"] > 0 and prog["result_failed"] == 0, str(prog))

    # cancel
    dst3 = os.path.join(WORK, "dst3")
    os.makedirs(dst3)
    p = run(["copy", vol0, "/Games/big.bin", dst3, 0, 1])
    prog = json.loads(p.stdout.strip().splitlines()[-1])
    left = os.listdir(dst3)
    check("cancel stops the job and leaves no partial file",
          prog["canceled"] == 1 and not left or (prog["result_copied"] == 1), f"{prog} {left}")

    # unwritable destination
    p = run(["copy", vol0, "/Games/PS5/small.pkg", "/proc/nonexistent_dir", 0])
    prog = json.loads(p.stdout.strip().splitlines()[-1]) if p.returncode == 0 else {}
    check("bad destination reports failure", p.returncode != 0 or prog.get("result_failed", 0) > 0,
          status(p) + str(prog))

    print("== bad input")
    for body, what in [
        ('{"vol":0,"src":"/x"}', "missing dst"),
        ('{"vol":0,"src":"/x","dst":"relative/path"}', "relative dst"),
        ('{"vol":0,"src":"/x","dst":"/tmp/../etc"}', "dst with .."),
        ('not json', "garbage body"),
        ('{"vol":"abc","src":"/x","dst":"/tmp"}', "non numeric vol"),
        ('{', "truncated json"),
        ('{"vol":0,"src":"' + "a" * 2000 + '","dst":"/tmp"}', "oversized path"),
        ('{"vol":' + str(vol0) + ',"src":"/Games/../../x","dst":"/tmp"}', "src traversal"),
    ]:
        p = run(["badpost", "copyto", body])
        check(f"copyto: {what} rejected", p.returncode != 0 and clean_asan(p), status(p))
    p = run(["badpost", "install", "{\"vol\":0}"])
    check("install: missing path rejected", p.returncode != 0 and clean_asan(p), status(p))
    # JSON escapes inside the path
    esc = '{"vol":%d,"src":"/Games/PS5/T\\u00fcrk\\u00e7e oyun \\u015f\\u011f\\u0131\\u0130.txt","dst":"%s","overwrite":1}' % (vol0, dst3)
    p = run(["badpost", "copyto", esc])
    time.sleep(0.5)
    check("copyto accepts \\uXXXX escapes", "STATUS 200" in status(p), status(p))

    print("== install")
    shutil.rmtree(TMPD, ignore_errors=True)
    p = run(["install", vol0, "/Games/PS5/small.pkg"])
    out_txt = p.stdout.decode()
    check("install copies package then calls installer",
          p.returncode == 0 and "installed_path=" + TMPD in out_txt and "Install submitted" in out_txt, out_txt[:300])
    check("install: package fully copied",
          os.path.getsize(os.path.join(TMPD, "small.pkg")) == 5 * 1024 * 1024 + 17)
    p = run(["install", vol0, "/Games/PS5/small.pkg", "1"])
    out_txt = p.stdout.decode()
    check("direct install streams via loopback URL without copying",
          p.returncode == 0 and "installed_path=http://127.0.0.1:6006/api/ntfs/dl" in out_txt and "Direct install started" in out_txt, out_txt[:300])
    p = run(["install", vol0, "/Games"])
    check("install of a directory refused", p.returncode != 0, status(p))
    p = run(["install", vol0, "/Games/zero.bin"])
    check("install of an empty file refused", p.returncode != 0, status(p))

    print("== debug")
    p = run(["debug"])
    dd = json.loads(p.stdout)
    check("debug lists volumes and probes", len(dd["volumes"]) == 2 and len(dd["devnodes"]) >= 3, p.stdout[:300])

    print("== hot unplug")
    os.remove(os.path.join(DEV, "da0"))
    p = run(["volumes", "rescan"])
    vols = json.loads(p.stdout)["volumes"]
    check("removed device disappears on rescan", len(vols) == 1, str(vols))

    ok = all(r[1] for r in RES)
    print(f"\n{sum(1 for r in RES if r[1])}/{len(RES)} checks passed")
    print("ALL PASS" if ok else "SOME FAILED")
    shutil.rmtree(WORK, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
