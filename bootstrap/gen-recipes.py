#!/usr/bin/env python3
"""Generate Voidix base-system recipes (milestone 4).
Each build script works in both vx modes: bootstrap (cross, $VX_HOST set)
and normal (native, $VX_HOST empty)."""
import os

REPO = '/home/claude/voidix-linux/recipes'
SUMS = {}
for line in open('/home/claude/build/sources.sha256'):
    h, f = line.split()
    SUMS[f] = h

URL = {
    'bash-5.3.tar.gz': 'https://ftp.gnu.org/gnu/bash/bash-5.3.tar.gz',
    'coreutils-9.12.tar.xz': 'https://ftp.gnu.org/gnu/coreutils/coreutils-9.12.tar.xz',
    'make-4.4.1.tar.gz': 'https://ftp.gnu.org/gnu/make/make-4.4.1.tar.gz',
    'sed-4.10.tar.xz': 'https://ftp.gnu.org/gnu/sed/sed-4.10.tar.xz',
    'grep-3.12.tar.xz': 'https://ftp.gnu.org/gnu/grep/grep-3.12.tar.xz',
    'gawk-5.4.1.tar.xz': 'https://ftp.gnu.org/gnu/gawk/gawk-5.4.1.tar.xz',
    'findutils-4.11.0.tar.xz': 'https://ftp.gnu.org/gnu/findutils/findutils-4.11.0.tar.xz',
    'diffutils-3.12.tar.xz': 'https://ftp.gnu.org/gnu/diffutils/diffutils-3.12.tar.xz',
    'patch-2.8.tar.xz': 'https://ftp.gnu.org/gnu/patch/patch-2.8.tar.xz',
    'tar-1.35.tar.xz': 'https://ftp.gnu.org/gnu/tar/tar-1.35.tar.xz',
    'gzip-1.15.tar.xz': 'https://ftp.gnu.org/gnu/gzip/gzip-1.15.tar.xz',
    'm4-1.4.21.tar.xz': 'https://ftp.gnu.org/gnu/m4/m4-1.4.21.tar.xz',
    'bison-3.8.2.tar.xz': 'https://ftp.gnu.org/gnu/bison/bison-3.8.2.tar.xz',
    'readline-8.3.tar.gz': 'https://ftp.gnu.org/gnu/readline/readline-8.3.tar.gz',
    'nano-9.2.tar.xz': 'https://ftp.gnu.org/gnu/nano/nano-9.2.tar.xz',
    'glibc-2.44.tar.xz': 'https://ftp.gnu.org/gnu/glibc/glibc-2.44.tar.xz',
    'binutils-2.47.tar.xz': 'https://ftp.gnu.org/gnu/binutils/binutils-2.47.tar.xz',
    'gcc-16.2.0.tar.xz': 'https://ftp.gnu.org/gnu/gcc/gcc-16.2.0/gcc-16.2.0.tar.xz',
    'gmp-6.3.0.tar.xz': 'https://ftp.gnu.org/gnu/gmp/gmp-6.3.0.tar.xz',
    'mpfr-4.2.2.tar.xz': 'https://ftp.gnu.org/gnu/mpfr/mpfr-4.2.2.tar.xz',
    'mpc-1.4.1.tar.xz': 'https://ftp.gnu.org/gnu/mpc/mpc-1.4.1.tar.xz',
    'ncurses-6.6.tar.gz': 'https://invisible-mirror.net/archives/ncurses/ncurses-6.6.tar.gz',
    'perl-5.44.0.tar.xz': 'https://www.cpan.org/src/5.0/perl-5.44.0.tar.xz',
    'Python-3.15.0.tar.xz': 'https://www.python.org/ftp/python/3.15.0/Python-3.15.0.tar.xz',
    'curl-8.23.0.tar.xz': 'https://curl.se/download/curl-8.23.0.tar.xz',
    'tzdata2026e.tar.gz': 'https://data.iana.org/time-zones/releases/tzdata2026e.tar.gz',
    'zlib-1.3.2.tar.xz': 'https://zlib.net/zlib-1.3.2.tar.xz',
    'file-5.48.tar.gz': 'https://astron.com/pub/file/file-5.48.tar.gz',
    'util-linux-2.42.tar.xz': 'https://cdn.kernel.org/pub/linux/utils/util-linux/v2.42/util-linux-2.42.tar.xz',
    'e2fsprogs-1.47.4.tar.xz': 'https://cdn.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.4/e2fsprogs-1.47.4.tar.xz',
    'procps-ng-4.0.7.tar.xz': 'https://downloads.sourceforge.net/project/procps-ng/Production/procps-ng-4.0.7.tar.xz',
    'bzip2-1.0.8.tar.gz': 'https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz',
    'xz-5.8.4.tar.xz': 'https://github.com/tukaani-project/xz/releases/download/v5.8.4/xz-5.8.4.tar.xz',
    'cmake-4.4.4.tar.gz': 'https://cmake.org/files/v4.4/cmake-4.4.4.tar.gz',
    'dosfstools-4.2.tar.gz': 'https://github.com/dosfstools/dosfstools/releases/download/v4.2/dosfstools-4.2.tar.gz',
    'linux-7.2.10.tar.xz': 'https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.2.10.tar.xz',
    'cacert-2026-09-25.pem': 'https://curl.se/ca/cacert-2026-09-25.pem',
    'pkgconf-3.0.8.tar.xz': 'https://distfiles.ariadne.space/pkgconf/pkgconf-3.0.8.tar.xz',
}

# Common configure invocation for autotools packages.
CONF = 'CONFIG_SITE= ./configure --prefix=/usr $VX_HOST --disable-nls'

R = {}
# Recipe releases above 1 (bumped when a recipe changes but the version doesn't).
RELEASE = {'gcc': 2, 'binutils': 2, 'glibc': 2, 'bzip2': 2, 'gmp': 2}

def recipe(name, version, desc, license, srcs, build, extra=''):
    R[name] = (version, desc, license, srcs, build.strip() + '\n', extra)

recipe('linux-headers', '7.2.10', 'Linux kernel API headers for building programs', 'GPL-2.0-only WITH Linux-syscall-note',
       ['linux-7.2.10.tar.xz'], '''
# Uses the build root's host compiler for the small helper tools; installs
# only sanitized headers (copied with cp: no rsync in Voidix).
make mrproper
make ARCH=x86_64 HOSTCC=gcc headers
find usr/include -type f ! -name '*.h' -delete
mkdir -p "$DEST/usr"
cp -r usr/include "$DEST/usr/"
''', 'strip = no\n')

recipe('glibc', '2.44', 'GNU C library', 'LGPL-2.1-or-later',
       ['glibc-2.44.tar.xz'], '''
# glibc picks its own FORTIFY level (configure option), never from CFLAGS.
CFLAGS=$(echo "$CFLAGS" | sed 's/-D_FORTIFY_SOURCE=[0-9]//')
CXXFLAGS=$(echo "$CXXFLAGS" | sed 's/-D_FORTIFY_SOURCE=[0-9]//')
export CFLAGS CXXFLAGS
mkdir build && cd build
printf 'rootsbindir=/usr/bin\\nslibdir=/usr/lib\\nrtlddir=/usr/lib\\n' > configparms
extra=
# Cross builds can't run the FORTIFY level check (GCC 16 supports 3).
[ -n "$VX_HOST" ] && extra="libc_cv_supported_fortify_source=3 libc_cv_test_supported_fortify_source=3"
../configure --prefix=/usr $VX_HOST --enable-kernel=7.2 --disable-nscd --disable-werror \\
	--enable-stack-protector=strong --enable-bind-now --enable-fortify-source=3 --enable-cet \\
	libc_cv_slibdir=/usr/lib $extra
make
make DESTDIR="$DEST" install
# Locale en_GB.UTF-8 (decided); only possible in normal mode (runs the new localedef).
if [ -z "$VX_HOST" ]; then
	mkdir -p "$DEST/usr/lib/locale"
	I18NPATH=../localedata ./testrun.sh ./locale/localedef --prefix="$DEST" \\
		-i ../localedata/locales/en_GB -f ../localedata/charmaps/UTF-8 en_GB.UTF-8
fi
# Packages never install into /etc or /var (stateless /etc).
rm -rf "$DEST/etc" "$DEST/var"
''', 'build-tools = bison python\n'
     '# Headers, static libraries, start files, link scripts and locale sources\n'
     '# are only needed for compiling; the daily system gets the rest.\n'
     'split       = glibc-dev usr/include/* usr/lib/*.a usr/lib/*.o usr/lib/lib*.so usr/share/i18n/*\n')

recipe('binutils', '2.47', 'GNU assembler, linker and binary tools', 'GPL-3.0-or-later',
       ['binutils-2.47.tar.xz'], '''
mkdir build && cd build
# Native builds name the system explicitly (config.guess would say "pc").
triplet=
[ -z "$VX_HOST" ] && triplet="--build=x86_64-voidix-linux-gnu --host=x86_64-voidix-linux-gnu --target=x86_64-voidix-linux-gnu"
../configure --prefix=/usr $VX_HOST $triplet --disable-nls --disable-werror --enable-shared \\
	--enable-64-bit-bfd --enable-gprofng=no --enable-new-dtags --enable-default-hash-style=gnu \\
	MAKEINFO=true
make tooldir=/usr MAKEINFO=true
make DESTDIR="$DEST" tooldir=/usr MAKEINFO=true install
for l in bfd ctf ctf-nobfd opcodes sframe; do rm -f "$DEST/usr/lib/lib$l.a" "$DEST/usr/lib/lib$l.la"; done
''')

recipe('gcc', '16.2.0', 'GNU C and C++ compilers', 'GPL-3.0-or-later WITH GCC-exception-3.1',
       ['gcc-16.2.0.tar.xz', 'gmp-6.3.0.tar.xz', 'mpfr-4.2.2.tar.xz', 'mpc-1.4.1.tar.xz'], '''
cd /src/gcc-16.2.0
ln -s ../gmp-6.3.0 gmp; ln -s ../mpfr-4.2.2 mpfr; ln -s ../mpc-1.4.1 mpc
# 64-bit libraries live in lib (merged /usr).
sed -i '/m64=/s/lib64/lib/' gcc/config/i386/t-linux64
# Build-machine helper programs get the build machine's flags (upstream bug).
sed -i '/^EXTRA_BUILD_FLAGS = \\\\$/a\\	CXXFLAGS="$(CXXFLAGS_FOR_BUILD)" \\\\' Makefile.in
mkdir build && cd build
extra=
if [ -n "$VX_HOST" ]; then
	# Bootstrap mode: built by the cross compiler; target libraries too, so
	# make them use POSIX threads (the cross compiler has none).
	sed -i '/thread_header =/s/@.*@/gthr-posix.h/' ../libgcc/Makefile.in ../libstdc++-v3/include/Makefile.in
	extra="--build=x86_64-pc-linux-gnu --target=x86_64-voidix-linux-gnu --with-build-sysroot=/home/claude/build/sysroot"
	export CFLAGS_FOR_TARGET="$CFLAGS" CXXFLAGS_FOR_TARGET="$CXXFLAGS"
	export LDFLAGS_FOR_TARGET="$LDFLAGS -L$PWD/x86_64-voidix-linux-gnu/libgcc"
	export CFLAGS_FOR_BUILD=-O2 CXXFLAGS_FOR_BUILD=-O2 LDFLAGS_FOR_BUILD=
else
	# Native: name the system explicitly (config.guess would say "pc").
	extra="--build=x86_64-voidix-linux-gnu --host=x86_64-voidix-linux-gnu --target=x86_64-voidix-linux-gnu"
	export CFLAGS_FOR_TARGET="$CFLAGS" CXXFLAGS_FOR_TARGET="$CXXFLAGS" LDFLAGS_FOR_TARGET="$LDFLAGS"
fi
# Default CPU: "lunarlake" (configure only accepts the identical arrowlake-s).
../configure --prefix=/usr $VX_HOST $extra \\
	--with-arch=arrowlake-s --with-tune=arrowlake-s \\
	--enable-default-pie --enable-default-ssp --enable-host-pie --enable-host-bind-now --enable-cet \\
	--enable-shared --enable-threads=posix --enable-__cxa_atexit --enable-languages=c,c++ \\
	--disable-multilib --disable-nls --disable-libsanitizer --disable-bootstrap MAKEINFO=true
make MAKEINFO=true
make DESTDIR="$DEST" MAKEINFO=true install
ln -s gcc "$DEST/usr/bin/cc"
rm -f "$DEST"/usr/lib/*.la
''', 'split       = gcc-libs usr/lib/libgcc_s.so* usr/lib/libstdc++.so* usr/lib/libatomic.so* usr/lib/libgomp.so* usr/lib/libitm.so* usr/lib/libquadmath.so*\n')

def gnu(name, ver, desc, lic, src, conf_extra='', pre='', post='', extra='', make_extra=''):
    recipe(name, ver, desc, lic, [src], f'''
{pre}{CONF} {conf_extra}
make {make_extra}
make DESTDIR="$DEST" {make_extra} install
{post}''', extra)

gnu('m4', '1.4.21', 'GNU macro processor', 'GPL-3.0-or-later', 'm4-1.4.21.tar.xz')
gnu('diffutils', '3.12', 'GNU file comparison tools', 'GPL-3.0-or-later', 'diffutils-3.12.tar.xz',
    'gl_cv_func_strcasecmp_works=y')
gnu('findutils', '4.11.0', 'GNU find and xargs', 'GPL-3.0-or-later', 'findutils-4.11.0.tar.xz',
    '--localstatedir=/var/lib/locate', post='rm -rf "$DEST/var"')
# gawk 5.4.1 built WITHOUT MPFR mis-handles an unset array element that was
# compared with "" (it later reads as "0"); found 2026-10-15 when it broke
# GCC's option scripts. Built with MPFR it behaves correctly.
gnu('gawk', '5.4.1', 'GNU awk', 'GPL-3.0-or-later', 'gawk-5.4.1.tar.xz', '--with-mpfr',
    pre="sed -i 's/extras//' Makefile.in\n", post='rm -f "$DEST"/usr/bin/gawk-5.4.1',
    extra='build-needs = gmp mpfr\n')
gnu('gmp', '6.3.0', 'GNU multiple precision arithmetic library', 'LGPL-3.0-or-later OR GPL-2.0-or-later',
    'gmp-6.3.0.tar.xz', '--disable-static --enable-cxx=no --disable-assembly',
    pre='# GMP 6.3.0 predates C23 (GCC 15+ default); its configure tests need C17.\n# Plain C instead of its hand-written assembly: the assembly lacks CET\n# markings, which would switch off shadow stacks for every program using gmp.\nexport CFLAGS="$CFLAGS -std=gnu17"\n')
gnu('mpfr', '4.2.2', 'GNU multiple precision floating-point library', 'LGPL-3.0-or-later',
    'mpfr-4.2.2.tar.xz', '--disable-static $cross_opts', extra='build-needs = gmp\n',
    pre='# Cross (bootstrap) builds: the cross compiler has no shared libgcc for\n# decimal-float helpers, so leave them out of the temporary mpfr.\ncross_opts=\n[ -n "$VX_HOST" ] && cross_opts=--disable-decimal-float\n')
gnu('grep', '3.12', 'GNU grep', 'GPL-3.0-or-later', 'grep-3.12.tar.xz')
gnu('gzip', '1.15', 'GNU gzip compression', 'GPL-3.0-or-later', 'gzip-1.15.tar.xz')
gnu('make', '4.4.1', 'GNU make', 'GPL-3.0-or-later', 'make-4.4.1.tar.gz', '--without-guile')
gnu('patch', '2.8', 'GNU patch', 'GPL-3.0-or-later', 'patch-2.8.tar.xz')
gnu('sed', '4.10', 'GNU stream editor', 'GPL-3.0-or-later', 'sed-4.10.tar.xz')
gnu('tar', '1.35', 'GNU tar', 'GPL-3.0-or-later', 'tar-1.35.tar.xz', '',
    pre='export FORCE_UNSAFE_CONFIGURE=1\n')
gnu('bison', '3.8.2', 'GNU parser generator', 'GPL-3.0-or-later', 'bison-3.8.2.tar.xz')
gnu('xz', '5.8.4', 'XZ compression library and tools', '0BSD AND GPL-2.0-or-later', 'xz-5.8.4.tar.xz',
    '--disable-static', extra='split       = xz-libs usr/lib/liblzma.so*\n')
gnu('coreutils', '9.12', 'GNU core utilities', 'GPL-3.0-or-later', 'coreutils-9.12.tar.xz',
    '--enable-install-program=hostname --enable-no-install-program=kill,uptime gl_cv_macro_MB_CUR_MAX_good=y',
    pre='export FORCE_UNSAFE_CONFIGURE=1\n')

recipe('ncurses', '6.6', 'Terminal handling library', 'MIT-open-group',
       ['ncurses-6.6.tar.gz'], '''
tic_path=
if [ -n "$VX_HOST" ]; then
	# Cross builds need a tic that runs on the build machine.
	mkdir build-tic
	(cd build-tic && CC=gcc CFLAGS=-O2 LDFLAGS= ../configure --prefix=/tmp/tic --without-shared --with-normal \\
		--without-debug --without-cxx-binding && make -C include && make -C ncurses && make -C progs tic)
	tic_path="TIC_PATH=$PWD/build-tic/progs/tic"
fi
CONFIG_SITE= ./configure --prefix=/usr $VX_HOST --mandir=/usr/share/man --with-shared --without-normal \\
	--without-cxx-binding --without-debug --without-ada --enable-pc-files --with-pkg-config-libdir=/usr/lib/pkgconfig \\
	--disable-stripping --with-manpage-format=normal
make
make DESTDIR="$DEST" $tic_path install
# Programs asking for the non-wide library get the wide one.
for l in ncurses form panel menu; do
	ln -sf lib${l}w.so "$DEST/usr/lib/lib$l.so"
	ln -sf ${l}w.pc "$DEST/usr/lib/pkgconfig/$l.pc"
done
ln -sf libncursesw.so "$DEST/usr/lib/libcurses.so"
sed -e 's/^#if.*XOPEN.*$/#if 1/' -i "$DEST/usr/include/curses.h"
''', 'split       = ncurses-libs usr/lib/lib*w.so.* usr/share/terminfo* usr/share/tabset*\n')

recipe('bash', '5.3', 'GNU Bourne-again shell', 'GPL-3.0-or-later',
       ['bash-5.3.tar.gz'], f'''
{CONF} --build=$(sh support/config.guess) --without-bash-malloc --with-installed-readline=no \\
	bash_cv_strtold_broken=no
make
make DESTDIR="$DEST" install
ln -s bash "$DEST/usr/bin/sh"
rm -rf "$DEST/usr/share/locale"
''', 'build-needs = ncurses ncurses-libs\n')

recipe('file', '5.48', 'File type identification', 'BSD-2-Clause',
       ['file-5.48.tar.gz'], '''
file_compile=
if [ -n "$VX_HOST" ]; then
	# Cross builds compile the magic database with a file of the same version.
	mkdir build-host
	(cd build-host && CC=gcc CFLAGS=-O2 LDFLAGS= ../configure --disable-bzlib --disable-libseccomp \\
		--disable-xzlib --disable-zlib --disable-zstdlib && make)
	file_compile="FILE_COMPILE=$PWD/build-host/src/file"
fi
CONFIG_SITE= ./configure --prefix=/usr $VX_HOST --build=$(./config.guess) --disable-libseccomp
make $file_compile
make DESTDIR="$DEST" install
''', 'split       = file-libs usr/lib/libmagic.so*\n')

recipe('bzip2', '1.0.8', 'bzip2 compression library and tools', 'bzip2-1.0.6',
       ['bzip2-1.0.8.tar.gz'], '''
# Plain Makefiles: shared library first, then the tools against it.
# Its shared-library makefile ignores LDFLAGS, so pass the link hardening via CC.
make -f Makefile-libbz2_so CC="$CC $LDFLAGS" CFLAGS="$CFLAGS -fPIC -D_FILE_OFFSET_BITS=64"
make clean
make CC="$CC" AR="${AR:-ar}" RANLIB="${RANLIB:-ranlib}" CFLAGS="$CFLAGS -D_FILE_OFFSET_BITS=64" LDFLAGS="$LDFLAGS" bzip2 bzip2recover
mkdir -p "$DEST/usr/bin" "$DEST/usr/lib" "$DEST/usr/include"
cp bzip2-shared "$DEST/usr/bin/bzip2"
cp bzip2recover bzdiff bzgrep bzmore "$DEST/usr/bin/"
ln -s bzip2 "$DEST/usr/bin/bunzip2"; ln -s bzip2 "$DEST/usr/bin/bzcat"
cp -a libbz2.so.1.0.8 "$DEST/usr/lib/"
ln -s libbz2.so.1.0.8 "$DEST/usr/lib/libbz2.so.1.0"
ln -s libbz2.so.1.0.8 "$DEST/usr/lib/libbz2.so"
cp bzlib.h "$DEST/usr/include/"
''', 'split       = bzip2-libs usr/lib/libbz2.so*\n')

recipe('zlib', '1.3.2', 'zlib compression library', 'Zlib',
       ['zlib-1.3.2.tar.xz'], '''
CHOST=$VX_TARGET ./configure --prefix=/usr
make
make DESTDIR="$DEST" install
rm -f "$DEST/usr/lib/libz.a"
''')

recipe('perl', '5.44.0', 'Perl 5 language (build tool)', 'GPL-1.0-or-later OR Artistic-1.0-Perl',
       ['perl-5.44.0.tar.xz'], '''
[ -n "$VX_HOST" ] && { echo "perl is built in normal mode only"; exit 1; }
sh Configure -des -Dprefix=/usr -Dvendorprefix=/usr -Dprivlib=/usr/lib/perl5/5.44/core_perl \\
	-Darchlib=/usr/lib/perl5/5.44/core_perl -Dsitelib=/usr/lib/perl5/5.44/site_perl \\
	-Dsitearch=/usr/lib/perl5/5.44/site_perl -Dvendorlib=/usr/lib/perl5/5.44/vendor_perl \\
	-Dvendorarch=/usr/lib/perl5/5.44/vendor_perl -Duseshrplib -Dusethreads \\
	-Doptimize="$CFLAGS" -Dldflags="$LDFLAGS" -Dman1dir=/usr/share/man/man1 -Dman3dir=/usr/share/man/man3
make
make DESTDIR="$DEST" install
''')

recipe('python', '3.15.0', 'Python 3 language (build tool)', 'PSF-2.0',
       ['Python-3.15.0.tar.xz'], '''
[ -n "$VX_HOST" ] && { echo "python is built in normal mode only"; exit 1; }
./configure --prefix=/usr --enable-shared --without-ensurepip --with-system-expat=no \\
	--disable-test-modules
make
make DESTDIR="$DEST" install
ln -sf python3 "$DEST/usr/bin/python"
''', 'build-needs = zlib bzip2 bzip2-libs xz xz-libs\n')

recipe('readline', '8.3', 'GNU readline line-editing library', 'GPL-3.0-or-later',
       ['readline-8.3.tar.gz'], f'''
{CONF} --disable-static --with-curses
make SHLIB_LIBS="-lncursesw"
make DESTDIR="$DEST" SHLIB_LIBS="-lncursesw" install
''', 'build-needs = ncurses ncurses-libs\n')

recipe('tzdata', '2026e', 'Time zone database', 'Public-Domain',
       ['tzdata2026e.tar.gz'], '''
# Compiled with glibc's zic; "slim" files are smallest.
Z="$DEST/usr/share/zoneinfo"
mkdir -p "$Z"
for f in africa antarctica asia australasia europe northamerica southamerica etcetera backward; do
	zic -b slim -d "$Z" "$f"
done
cp zone.tab zone1970.tab iso3166.tab "$Z/"
''', 'strip = no\n')

recipe('util-linux', '2.42', 'Linux system utilities (mount, lsblk, fdisk...)', 'GPL-2.0-or-later',
       ['util-linux-2.42.tar.xz'], f'''
{CONF} --runstatedir=/run --disable-static --disable-chfn-chsh --disable-login --disable-nologin \\
	--disable-su --disable-setpriv --disable-runuser --disable-pylibmount --disable-liblastlog2 \\
	--disable-wall --disable-write --disable-makeinstall-chown --disable-makeinstall-setuid \\
	--without-python --without-systemd --without-systemdsystemunitdir --without-udev \\
	--without-econf --disable-bash-completion
make
make DESTDIR="$DEST" install
''', 'build-needs = ncurses ncurses-libs\nsplit       = util-linux-libs usr/lib/lib*.so.*\n')

recipe('e2fsprogs', '1.47.4', 'ext4 filesystem tools', 'GPL-2.0-only',
       ['e2fsprogs-1.47.4.tar.xz'], '''
mkdir build && cd build
CONFIG_SITE= ../configure --prefix=/usr --sysconfdir=/usr/share/e2fsprogs --enable-elf-shlibs \\
	--disable-libblkid --disable-libuuid --disable-uuidd --disable-fsck --disable-nls \\
	--without-crond-dir --without-udev-rules-dir --without-systemd-unit-dir
make
make DESTDIR="$DEST" install
rm -f "$DEST"/usr/lib/*.a
rm -rf "$DEST/etc"
''', 'build-needs = util-linux util-linux-libs\n')

recipe('dosfstools', '4.2', 'FAT filesystem tools (boot partition)', 'GPL-3.0-or-later',
       ['dosfstools-4.2.tar.gz'], f'''
{CONF} --enable-compat-symlinks --mandir=/usr/share/man
make
make DESTDIR="$DEST" install
''')

recipe('procps-ng', '4.0.7', 'Process tools: ps, top, free', 'GPL-2.0-or-later',
       ['procps-ng-4.0.7.tar.xz'], f'''
{CONF} --disable-static --disable-kill --without-systemd --with-ncurses
make
make DESTDIR="$DEST" install
''', 'build-needs = ncurses ncurses-libs\nbuild-tools = pkgconf pkgconf-libs\n')

recipe('nano', '9.2', 'GNU nano text editor', 'GPL-3.0-or-later',
       ['nano-9.2.tar.xz'], f'''
{CONF} --enable-utf8 --sysconfdir=/usr/share/nano
make
make DESTDIR="$DEST" install
''', 'build-needs = ncurses ncurses-libs\n')

recipe('cmake', '4.4.4', 'CMake build system (build tool)', 'BSD-3-Clause',
       ['cmake-4.4.4.tar.gz'], '''
[ -n "$VX_HOST" ] && { echo "cmake is built in normal mode only"; exit 1; }
./bootstrap --prefix=/usr --parallel="$JOBS" --no-system-libs --mandir=/share/man \\
	--docdir=/share/doc/cmake -- -DCMAKE_USE_OPENSSL=OFF -DBUILD_CursesDialog=OFF -DBUILD_TESTING=OFF
make
make DESTDIR="$DEST" install
''')


recipe('ca-certificates', '2026.09.25', 'Trusted certificate authorities (Mozilla, via curl.se)', 'MPL-2.0',
       ['cacert-2026-09-25.pem'], '''
# Stateless /etc: the bundle lives in /usr; curl is built to look here.
mkdir -p "$DEST/usr/share/ca-certificates"
cp /src/cacert-2026-09-25.pem "$DEST/usr/share/ca-certificates/cacert.pem"
''', 'strip = no\n')

recipe('curl', '8.23.0', 'curl: URL transfers over HTTPS (Mbed TLS)', 'curl',
       ['curl-8.23.0.tar.xz'], f'''
{CONF} --disable-static --with-mbedtls --with-zlib --with-zstd --without-libpsl --without-brotli \\
	--without-nghttp2 --without-libidn2 --disable-ldap --disable-ldaps --disable-manual \\
	--with-ca-bundle=/usr/share/ca-certificates/cacert.pem --without-ca-path
make
make DESTDIR="$DEST" install
''', 'build-needs = mbedtls zlib zstd zstd-libs\nneeds       = ca-certificates\nsplit       = curl-libs usr/lib/libcurl.so*\n')

recipe('pkgconf', '3.0.8', 'pkgconf: library build-flag lookup (pkg-config), build tool', 'ISC',
       ['pkgconf-3.0.8.tar.xz'], f'''
{CONF} --disable-static --with-system-libdir=/usr/lib --with-system-includedir=/usr/include
make
make DESTDIR="$DEST" install
ln -s pkgconf "$DEST/usr/bin/pkg-config"
''', 'split       = pkgconf-libs usr/lib/libpkgconf.so*\n')

for name, (version, desc, lic, srcs, build, extra) in R.items():
    d = os.path.join(REPO, name)
    os.makedirs(d, exist_ok=True)
    info = [f'name        = {name}', f'version     = {version}', f'release     = {RELEASE.get(name, 1)}',
            f'description = {desc}', f'license     = {lic}']
    for s in srcs:
        info.append(f'source      = {URL[s]}')
        info.append(f'sha256      = {SUMS[s]}')
    with open(os.path.join(d, 'info'), 'w') as f:
        f.write('\n'.join(info) + '\n' + extra)
    with open(os.path.join(d, 'build'), 'w') as f:
        f.write(build)
print(len(R), 'recipes written:', ' '.join(sorted(R)))
