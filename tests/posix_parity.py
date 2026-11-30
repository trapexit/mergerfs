#!/usr/bin/env python3

import ctypes
import errno
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager


libc = ctypes.CDLL(None, use_errno=True)
libc.access.argtypes = [ctypes.c_char_p, ctypes.c_int]
libc.access.restype = ctypes.c_int


def find_mergerfs():
    script_dir = os.path.dirname(os.path.realpath(__file__))
    build_path = os.path.join(script_dir, "..", "build", "mergerfs")
    if os.path.isfile(build_path):
        return os.path.realpath(build_path)
    return shutil.which("mergerfs")


def find_fusermount():
    return shutil.which("fusermount3") or shutil.which("fusermount")


def has_tool(name):
    return shutil.which(name) is not None


def mount_mergerfs(branches, mountpoint, options=None):
    mergerfs_bin = find_mergerfs()
    if mergerfs_bin is None:
        raise RuntimeError("mergerfs binary not found")
    if options is None:
        options = "defaults,use_ino,category.create=mfs"
    if os.geteuid() == 0:
        options += ",allow_other"
    branch_arg = ":".join(branches)
    cmd = [mergerfs_bin, branch_arg, mountpoint, "-o", options]
    subprocess.run(cmd, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


class UnmountError(Exception):
    """Teardown failure, not a RuntimeError that callers treat as a skip."""


def is_mount_point(path):
    # Resolve symlinked parents, but never stat a dead FUSE mount on Linux.
    parent, leaf = os.path.split(os.path.abspath(path))
    path = os.path.join(os.path.realpath(parent), leaf)
    if sys.platform.startswith("linux"):
        encoded = os.fsencode(path)
        # mountinfo escapes whitespace and backslashes as octal; compare
        # the escaped path directly. Read errors must not authorize rmtree.
        encoded = re.sub(rb"[\t\n \\]", lambda m: b"\\%03o" % m[0][0], encoded)
        with open("/proc/self/mountinfo", "rb") as table:
            return any(line.split()[4] == encoded for line in table)
    try:
        child = os.lstat(path)
    except FileNotFoundError:
        return False
    return child.st_dev != os.stat(parent).st_dev


def unmount_mergerfs(mountpoint):
    """Return only after the mount is detached or was confirmed absent."""
    if not is_mount_point(mountpoint):
        return
    um = find_fusermount()
    if um is None:
        raise RuntimeError("fusermount3/fusermount not found")
    for attempt in range(3):
        result = subprocess.run([um, "-u", mountpoint], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        if not is_mount_point(mountpoint):
            return
        time.sleep(1)
    result = subprocess.run([um, "-uz", mountpoint], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if not is_mount_point(mountpoint):
        return
    stderr = result.stderr.decode("utf-8", errors="replace").strip()
    raise UnmountError(f"failed to unmount {mountpoint} "
                       f"(fusermount exit {result.returncode}): {stderr}")


@contextmanager
def mergerfs_mount(num_branches=2, options=None):
    mergerfs_bin = find_mergerfs()
    if mergerfs_bin is None:
        raise RuntimeError("mergerfs binary not found")
    if find_fusermount() is None:
        raise RuntimeError("fusermount3/fusermount not found")

    tests_dir = os.path.dirname(os.path.realpath(__file__))
    tmp_parent = os.path.join(tests_dir, ".test_tmp")
    os.makedirs(tmp_parent, exist_ok=True)
    tmpdir = tempfile.mkdtemp(prefix="mergerfs_test_", dir=tmp_parent)
    mountpoint = None
    try:
        branches = [os.path.join(tmpdir, f"branch{i}") for i in range(num_branches)]
        for b in branches:
            os.makedirs(b, exist_ok=True)
        mountpoint = os.path.join(tmpdir, "mp")
        os.makedirs(mountpoint, exist_ok=True)
        mount_mergerfs(branches, mountpoint, options)
        yield mountpoint, branches
    finally:
        # Never rmtree through an attached or uninspectable mount, even
        # if the mount command raised after attaching. Preserve the body
        # exception when cleanup also fails.
        body_failed = sys.exc_info()[0] is not None
        try:
            if mountpoint is not None:
                unmount_mergerfs(mountpoint)
        except Exception as exc:
            print(f"fixture preserved at {tmpdir}: {exc}", file=sys.stderr)
            if not body_failed:
                raise
        else:
            shutil.rmtree(tmpdir, ignore_errors=True)


def temp_dir(root):
    """Create a temporary directory within the given root directory."""
    return tempfile.mkdtemp(dir=root)


def cleanup_dir(path):
    """Recursively remove a directory and its contents, ignoring errors."""
    if path and os.path.exists(path):
        try:
            shutil.rmtree(path, ignore_errors=True)
        except Exception:
            pass


def invoke(callable_):
    try:
        return True, callable_(), 0
    except OSError as exc:
        return False, None, exc.errno


def compare_calls(name, merge_call, native_call, value_cmp=None, close_fds=False):
    m_ok, m_val, m_errno = invoke(merge_call)
    n_ok, n_val, n_errno = invoke(native_call)

    if close_fds:
        # WARNING: close_fds=True should only be used when the callable
        # returns an fd (non-negative int from os.open etc.), NOT when it
        # returns arbitrary integers (e.g., byte counts, offsets).
        try:
            if m_ok:
                close_if_fd(m_val)
        finally:
            if n_ok:
                close_if_fd(n_val)

    if m_ok != n_ok:
        return (
            f"{name}: success mismatch mergerfs={m_ok} native={n_ok} "
            f"(mergerfs_errno={m_errno} native_errno={n_errno})"
        )
    if m_errno != n_errno:
        return f"{name}: errno mismatch mergerfs={m_errno} native={n_errno}"
    if m_ok and value_cmp is not None and not value_cmp(m_val, n_val):
        return f"{name}: value mismatch mergerfs={m_val!r} native={n_val!r}"

    return None


def access_raw(path, mode):
    ctypes.set_errno(0)
    rv = libc.access(path.encode(), mode)
    err = ctypes.get_errno()
    return rv, err


def compare_access(name, merge_path, native_path, mode, expect_errno=None):
    m_rv, m_errno = access_raw(merge_path, mode)
    n_rv, n_errno = access_raw(native_path, mode)

    if m_rv != n_rv:
        return f"{name}: return mismatch mergerfs={m_rv} native={n_rv}"
    if m_errno != n_errno:
        return f"{name}: errno mismatch mergerfs={m_errno} native={n_errno}"
    if expect_errno is not None and n_errno != expect_errno:
        return f"{name}: expected errno={expect_errno}, got errno={n_errno}"

    return None


def stat_cmp_basic(lhs, rhs):
    return (
        stat.S_IFMT(lhs.st_mode) == stat.S_IFMT(rhs.st_mode)
        and stat.S_IMODE(lhs.st_mode) == stat.S_IMODE(rhs.st_mode)
        and lhs.st_size == rhs.st_size
    )


def cleanup_paths(paths):
    for path in paths:
        try:
            if os.path.islink(path) or os.path.isfile(path):
                os.unlink(path)
            elif os.path.isdir(path):
                os.rmdir(path)
        except FileNotFoundError:
            pass


def close_if_fd(value):
    if isinstance(value, int) and value >= 0:
        try:
            os.close(value)
        except OSError:
            pass


def fail(msg):
    print(msg, end="")
    return 1


def errno_name(err):
    return errno.errorcode.get(err, str(err))


def join(root, rel):
    return os.path.join(root, rel)


def ensure_parent(path):
    os.makedirs(os.path.dirname(path), exist_ok=True)


def touch(path, data=b"x", mode=0o644):
    ensure_parent(path)
    with open(path, "wb") as fp:
        fp.write(data)
    os.chmod(path, mode)


def mergerfs_ctrl_file(mount):
    return join(mount, ".mergerfs")


def mergerfs_key(option_key):
    return f"user.mergerfs.{option_key}"


def mergerfs_get_option(mount, option_key):
    raw = os.getxattr(mergerfs_ctrl_file(mount), mergerfs_key(option_key))
    return raw.decode("utf-8", errors="surrogateescape")


def mergerfs_set_option(mount, option_key, value):
    if isinstance(value, bytes):
        payload = value
    else:
        payload = str(value).encode("utf-8")
    os.setxattr(mergerfs_ctrl_file(mount), mergerfs_key(option_key), payload)


def parse_allpaths(raw):
    if isinstance(raw, str):
        raw = raw.encode("utf-8", errors="surrogateescape")
    paths = []
    for p in raw.split(b"\0"):
        if not p:
            continue
        paths.append(p.decode("utf-8", errors="surrogateescape"))
    return paths


def _parse_branch_entry(entry):
    entry = entry.strip()
    if not entry:
        return None
    if "=" in entry:
        return entry.split("=", 1)[0]
    return entry


def mergerfs_branches(mount):
    raw = mergerfs_get_option(mount, "branches")
    branches = []
    for entry in raw.split(":"):
        path = _parse_branch_entry(entry)
        if path:
            branches.append(path)
    return branches


def underlying_path(mount, rel):
    branches = mergerfs_branches(mount)
    if not branches:
        raise RuntimeError("no mergerfs branches configured")
    return os.path.join(branches[0], rel)


def pair_paths(mount, rel):
    return join(mount, rel), underlying_path(mount, rel)


def should_compare_inode(mount):
    try:
        inodecalc = mergerfs_get_option(mount, "inodecalc").strip().lower()
    except OSError:
        return False
    return inodecalc == "passthrough"


def mergerfs_fullpath(path):
    raw = os.getxattr(path, "user.mergerfs.fullpath")
    return raw.decode("utf-8", errors="surrogateescape")
