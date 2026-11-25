# Build

**NOTE:** Prebuilt packages can be found at and recommended for most
users: https://github.com/trapexit/mergerfs/releases

**NOTE:** Only tagged releases are supported. `master` and other
branches should be considered works in progress.

First, get the code from [github](https://github.com/trapexit/mergerfs).

```
$ git clone https://github.com/trapexit/mergerfs.git
$ # or
$ wget https://github.com/trapexit/mergerfs/releases/download/<ver>/mergerfs-<ver>.tar.gz
```

## Debian / Ubuntu

```
$ cd mergerfs
$ sudo buildtools/install-build-pkgs
$ . /etc/mergerfs-build-env
$ make deb
$ sudo dpkg -i build/pkgs/mergerfs_<version>_<arch>.deb
```

Debian package compilation uses the available CPUs by default. To limit
parallelism, set `DEB_BUILD_OPTIONS`:

```
$ DEB_BUILD_OPTIONS=parallel=4 make deb
```

## RHEL / CentOS / Rocky / Fedora

```
$ su -
# cd mergerfs
# buildtools/install-build-pkgs
# make rpm
# rpm -i rpmbuild/RPMS/<arch>/mergerfs-<version>-1.<dist>.<arch>.rpm
```

Distributions that enforce RPM signature checking reject the unsigned
local build. When installing a locally built RPM that you built and
trust, pass `--nosignature` to `rpm`.

mergerfs requires a C++20 compiler and standard library that support
atomic waiting, such as GCC 11 or newer. The system `g++` on RHEL /
Rocky 8 is too old. On RHEL / Rocky `install-build-pkgs` installs the
newest GCC Toolset when it is newer than the system compiler, and the
Rocky Linux container builds use it. When `CXX` is unset and the
default `g++` can't build C++20, `make rpm` activates the newest
installed GCC Toolset automatically. If the selected compiler lacks
the annobin plugin that the RPM build flags load, `make rpm` also
disables RPM's annobin annotations (`--undefine _annotated_build`).
Both the Rocky 10 `/usr/lib/gcc-toolset/<version>-env.source`
activation script and the older `/opt/rh/gcc-toolset-<version>/enable`
layout are supported. To build outside of `make rpm` on such systems
(for example `make` or `make install`) activate the toolset first:

```
# . /opt/rh/gcc-toolset-<version>/enable
# make
```

## Container packages

Package build targets are defined in `buildtools/containerfiles/`, with
the standard distro targets listed in `buildtools/target-containers.txt`.
Debian release builds target Debian 12 and 13. Other targets include
Fedora 45 on `amd64` and `arm64`, and Ubuntu 26.10 on `amd64`, `arm64`,
`armhf`, and `riscv64`. Foreign-architecture builds require QEMU/binfmt
support.

Standalone static archives (`mergerfs-<version>-static-linux_<arch>.tar.gz`)
are built with `make release-static`, which selects every `static.<arch>`
containerfile: `amd64`, `arm64`, `armhf`, `i386`, and `riscv64`.
`make release-all` builds every containerfile in the directory. A target
name that matches no containerfile (exact or substring) makes
`buildtools/build-release` fail with `no package targets match '<name>'`;
there is no installer target.

For a release, pass the intended tag to the Makefile (`GITREF=<tag>`)
or call `buildtools/build-release` directly with both `--git-repo` (the
repository for the container to clone) and `--branch` (the intended
tag); the script fails when either is missing. The named ref must be
available in that repository. A failed target gives the driver a
nonzero exit status; `build-report.txt` in the output directory lists
each target's result.

## Generic Linux

Have git, g++ or clang, make, python installed.


```
$ cd mergerfs
$ make
$ sudo make install
```

## FreeBSD

Have git, g++ or clang, gmake, python installed.

```
$ cd mergerfs
$ gmake
$ gmake install # as root
```


## Build options

```
$ make help
usage: make ARG
USE_XATTR=0     - build program without xattrs functionality
STATIC=1        - build static binary
LTO=1           - build with link time optimization
SANITIZE=1      - build with sanitizers (address,undefined,leak)
SANITIZE=list   - build with custom sanitizers (comma separated)
CLEANUP=1       - cleanup images between release build process
PKGDIR=/dir/    - location for release build pkgs
GITREF=gitref   - gitref to use for release builds
```

A plain `make` builds the debug profile (`-O0 -g3`, assertions
enabled). `make release` builds the binaries and `preload.so` with
`-O3` and assertions disabled. It rebuilds the objects, binaries and
vendored libfuse so debug objects cannot end up in the release build.
It leaves packages and reports in `build/pkgs/` (or your `PKGDIR`)
alone. `make clean` still removes the entire `build/` directory.
`make NDEBUG=1` selects the same release flags without cleaning; the
static package builds use it together with `LTO=1 STATIC=1`.
