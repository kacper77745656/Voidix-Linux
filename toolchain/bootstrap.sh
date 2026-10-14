#!/bin/sh
# Voidix toolchain bootstrap (milestone 1).
#
# Stage 1: with the host's compiler, build a cross toolchain for
#          x86_64-voidix-linux-gnu into $TOOLS, plus Linux headers, glibc
#          and libstdc++ into $SYSROOT.
# Stage 2: with that cross toolchain, build the final binutils and GCC
#          that run on Voidix itself (installed into $SYSROOT/usr).
#
# Every finished step leaves a stamp in $WORK/stamps, so re-running the
# script continues where it stopped.
#
# Usage: bootstrap.sh            (WORK defaults to /home/claude/build)
set -eu

WORK=${WORK:-/home/claude/build}
SRC=$WORK/src
BLD=$WORK/bld
SYSROOT=$WORK/sysroot
# Temporary cross tools live in /tools inside the sysroot (removed later).
TOOLS=$SYSROOT/tools
STAMPS=$WORK/stamps
TARGET=x86_64-voidix-linux-gnu
JOBS=${JOBS:-$(nproc)}

BINUTILS=binutils-2.47
GCC=gcc-16.2.0
GLIBC=glibc-2.44
LINUX=linux-7.2.10
GMP=gmp-6.3.0
MPFR=mpfr-4.2.2
MPC=mpc-1.4.1

# Reproducibility: fixed timestamp, and no build paths in the output.
export SOURCE_DATE_EPOCH=1760400000
export LC_ALL=C TZ=UTC
MAP="-ffile-prefix-map=$WORK=/voidix-build"

# Flags for code that runs on Voidix (decided: -O2, full Lunar Lake,
# standard hardening). PIE and the stack protector are also compiled
# into GCC as defaults below.
ARCH="-march=lunarlake -mtune=lunarlake"
TCFLAGS="-O2 $ARCH -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fcf-protection=full $MAP"
TLDFLAGS="-Wl,-z,relro,-z,now"
# glibc sets its own stack protector and FORTIFY level through configure.
# GCC's configure does not accept "lunarlake" as a default (missing from
# gcc/config.gcc), but inside GCC "lunarlake" and "arrowlake-s" are the
# same entry (same ISA, same tuning), so the default uses that name.
CONF_ARCH=arrowlake-s
GLIBC_CFLAGS="-O2 $ARCH -pipe -fcf-protection=full $MAP"

export PATH=$TOOLS/bin:$PATH
mkdir -p "$BLD" "$TOOLS" "$SYSROOT" "$STAMPS"

step() {  # step NAME: true if NAME still has to run
	if [ -e "$STAMPS/$1" ]; then echo "== $1: already done"; return 1; fi
	echo "== $1: start $(date -u +%H:%M:%S)"; return 0
}
done_step() { touch "$STAMPS/$1"; echo "== $1: done $(date -u +%H:%M:%S)"; }
fresh() { rm -rf "$BLD/$1"; mkdir -p "$BLD/$1"; cd "$BLD/$1"; }

# Merged /usr layout inside the sysroot.
if step layout; then
	mkdir -p "$SYSROOT/usr/bin" "$SYSROOT/usr/lib" "$SYSROOT/usr/include"
	ln -sfn usr/bin "$SYSROOT/bin"
	ln -sfn usr/bin "$SYSROOT/sbin"
	ln -sfn usr/lib "$SYSROOT/lib"
	ln -sfn usr/lib "$SYSROOT/lib64"
	ln -sfn bin "$SYSROOT/usr/sbin"
	ln -sfn lib "$SYSROOT/usr/lib64"
	done_step layout
fi

# GCC builds its math helpers (GMP, MPFR, MPC) in-tree.
if step gcc-deps; then
	ln -sfn ../$GMP "$SRC/$GCC/gmp"
	ln -sfn ../$MPFR "$SRC/$GCC/mpfr"
	ln -sfn ../$MPC "$SRC/$GCC/mpc"
	# 64-bit libraries go in lib, not lib64 (merged /usr).
	sed -i '/m64=/s/lib64/lib/' "$SRC/$GCC/gcc/config/i386/t-linux64"
	done_step gcc-deps
fi

# ---------------- Stage 1: cross toolchain ----------------

if step binutils-1; then
	fresh binutils-1
	"$SRC/$BINUTILS/configure" --prefix="$TOOLS" --target=$TARGET \
		--with-sysroot="$SYSROOT" --disable-nls --disable-werror \
		--enable-gprofng=no --enable-new-dtags --enable-default-hash-style=gnu
	make -j"$JOBS"
	make install
	done_step binutils-1
fi

if step gcc-1; then
	fresh gcc-1
	"$SRC/$GCC/configure" --prefix="$TOOLS" --target=$TARGET \
		--with-sysroot="$SYSROOT" --with-glibc-version=2.44 \
		--with-newlib --without-headers \
		--with-arch=$CONF_ARCH --with-tune=$CONF_ARCH \
		--enable-default-pie --enable-default-ssp \
		--disable-nls --disable-shared --disable-multilib --disable-threads \
		--disable-libatomic --disable-libgomp --disable-libquadmath \
		--disable-libssp --disable-libvtv --disable-libstdcxx \
		--enable-languages=c,c++
	make -j"$JOBS"
	make install
	# Full limits.h (the --without-headers build installs a stub).
	cd "$SRC/$GCC"
	cat gcc/limitx.h gcc/glimits.h gcc/limity.h > \
		"$(dirname "$($TARGET-gcc -print-libgcc-file-name)")/include/limits.h"
	done_step gcc-1
fi

if step linux-headers; then
	# Install into a separate folder, never editing the source tree
	# (the kernel build later needs it pristine).
	cd "$SRC/$LINUX"
	rm -rf "$BLD/linux-headers"
	make O="$BLD/linux-headers" ARCH=x86_64 INSTALL_HDR_PATH="$BLD/linux-headers/out" headers_install
	cp -r "$BLD/linux-headers/out/include/." "$SYSROOT/usr/include/"
	done_step linux-headers
fi

# glibc's FORTIFY level check links a test program, which cannot work
# before glibc exists; GCC 16 supports level 3, so the answer is preset.
if step glibc; then
	fresh glibc
	echo "rootsbindir=/usr/bin" > configparms
	echo "slibdir=/usr/lib" >> configparms
	echo "rtlddir=/usr/lib" >> configparms
	CFLAGS="$GLIBC_CFLAGS" CXXFLAGS="$GLIBC_CFLAGS" \
	"$SRC/$GLIBC/configure" --prefix=/usr --host=$TARGET \
		--build="$("$SRC/$GLIBC/scripts/config.guess")" \
		--with-headers="$SYSROOT/usr/include" --enable-kernel=7.2 \
		--disable-nscd --disable-werror \
		--enable-stack-protector=strong --enable-bind-now \
		--enable-fortify-source=3 --enable-cet \
		libc_cv_slibdir=/usr/lib \
		libc_cv_supported_fortify_source=3 \
		libc_cv_test_supported_fortify_source=3
	make -j"$JOBS"
	make DESTDIR="$SYSROOT" install
	# The loader path every x86-64 program asks for: /lib64 -> usr/lib.
	test -e "$SYSROOT/lib64/ld-linux-x86-64.so.2"
	done_step glibc
fi

if step sanity-1; then
	cd "$BLD"
	echo 'int main(void){return 0;}' > sanity.c
	$TARGET-gcc sanity.c -o sanity
	$TARGET-readelf -l sanity | grep -q 'interpreter: /lib64/ld-linux-x86-64.so.2'
	$TARGET-readelf -h sanity | grep -q 'DYN'   # PIE by default
	rm -f sanity sanity.c
	done_step sanity-1
fi

if step libstdcxx-1; then
	fresh libstdcxx-1
	CXXFLAGS="$TCFLAGS" \
	"$SRC/$GCC/libstdc++-v3/configure" --host=$TARGET \
		--build="$("$SRC/$GCC/config.guess")" --prefix=/usr \
		--disable-multilib --disable-nls --disable-libstdcxx-pch \
		--with-gxx-include-dir=/tools/$TARGET/include/c++/16.2.0
	make -j"$JOBS"
	make DESTDIR="$SYSROOT" install
	rm -f "$SYSROOT"/usr/lib/lib*.la
	done_step libstdcxx-1
fi

# ---------------- Stage 2: final toolchain ----------------
# Built by the stage 1 cross compiler, linked against our glibc,
# runs on Voidix (not on the build host).

if step binutils-2; then
	fresh binutils-2
	CFLAGS="$TCFLAGS" CXXFLAGS="$TCFLAGS" LDFLAGS="$TLDFLAGS" \
	"$SRC/$BINUTILS/configure" --prefix=/usr --host=$TARGET \
		--build="$("$SRC/$BINUTILS/config.guess")" \
		--disable-nls --disable-werror --enable-shared --enable-64-bit-bfd \
		--enable-gprofng=no --enable-new-dtags --enable-default-hash-style=gnu
	make -j"$JOBS"
	make DESTDIR="$SYSROOT" install
	for l in bfd ctf ctf-nobfd opcodes sframe; do
		rm -f "$SYSROOT/usr/lib/lib$l.a" "$SYSROOT/usr/lib/lib$l.la"
	done
	done_step binutils-2
fi

if step gcc-2; then
	fresh gcc-2
	# This stage builds target libraries with the thread-less stage 1
	# compiler; make libgcc/libstdc++ use POSIX threads anyway.
	sed -i '/thread_header =/s/@.*@/gthr-posix.h/' \
		"$SRC/$GCC/libgcc/Makefile.in" "$SRC/$GCC/libstdc++-v3/include/Makefile.in"
	# Upstream passes our (Lunar Lake) CXXFLAGS to the helper programs that
	# run on the build machine; give them the build machine's flags.
	grep -q 'CXXFLAGS="$(CXXFLAGS_FOR_BUILD)" \\$' "$SRC/$GCC/Makefile.in" ||
	sed -i '/^EXTRA_BUILD_FLAGS = \\$/a\	CXXFLAGS="$(CXXFLAGS_FOR_BUILD)" \\' "$SRC/$GCC/Makefile.in"
	CFLAGS="$TCFLAGS" CXXFLAGS="$TCFLAGS" LDFLAGS="$TLDFLAGS" \
	CFLAGS_FOR_TARGET="$TCFLAGS" CXXFLAGS_FOR_TARGET="$TCFLAGS" \
	LDFLAGS_FOR_TARGET="$TLDFLAGS -L$BLD/gcc-2/$TARGET/libgcc" \
	CFLAGS_FOR_BUILD="-O2" CXXFLAGS_FOR_BUILD="-O2" LDFLAGS_FOR_BUILD="" \
	"$SRC/$GCC/configure" --prefix=/usr \
		--build="$("$SRC/$GCC/config.guess")" --host=$TARGET --target=$TARGET \
		--with-build-sysroot="$SYSROOT" \
		--with-arch=$CONF_ARCH --with-tune=$CONF_ARCH \
		--enable-default-pie --enable-default-ssp \
		--enable-host-pie --enable-host-bind-now --enable-cet \
		--enable-shared --enable-threads=posix --enable-__cxa_atexit \
		--disable-multilib --disable-nls --disable-libsanitizer \
		--disable-bootstrap \
		--enable-languages=c,c++
	make -j"$JOBS"
	make DESTDIR="$SYSROOT" install
	ln -sfn gcc "$SYSROOT/usr/bin/cc"
	done_step gcc-2
fi

echo "== bootstrap complete"
