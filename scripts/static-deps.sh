#!/bin/sh
# Builds static zlib, openssl, c-ares, curl into $MUSL_DEPS.
# Native compiler on musl systems (Alpine etc.), zig cc everywhere else.
set -eu

P="${MUSL_DEPS:-$HOME/musl-deps}"
SRC="$P/src"
ZLIB_VER=${ZLIB_VER:-1.3.1}
OPENSSL_VER=${OPENSSL_VER:-3.3.2}
CARES_VER=${CARES_VER:-1.34.5}
CURL_VER=${CURL_VER:-8.11.1}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}

is_musl() {
  [ "$(uname -o 2>/dev/null)" = "Android" ] && return 1
  for f in /lib/ld-musl-* /usr/lib/ld-musl-*; do
    [ -e "$f" ] && return 0
  done
  return 1
}

case "$(uname -m)" in
  aarch64|arm64) ARCH=aarch64; ZT=aarch64-linux-musl;     OSSL=linux-aarch64 ;;
  x86_64|amd64)  ARCH=x86_64;  ZT=x86_64-linux-musl;      OSSL=linux-x86_64 ;;
  armv7*|armv8l) ARCH=arm;     ZT=arm-linux-musleabihf;   OSSL=linux-armv4 ;;
  *) echo "unsupported arch: $(uname -m)" >&2; exit 1 ;;
esac

mkdir -p "$P/bin" "$P/lib" "$P/include" "$SRC"

if is_musl; then
  echo "==> musl system detected, using native compiler"
  CC_BIN="${CC_NATIVE:-cc}"
  AR_BIN=ar; RANLIB_BIN=ranlib; HOST_ARG=""
else
  echo "==> not musl, using zig cc ($ZT)"
  command -v zig >/dev/null || { echo "zig not found (Termux: pkg i zig)" >&2; exit 1; }
  printf '#!/bin/sh\nexec zig cc -target %s "$@"\n' "$ZT" > "$P/bin/zcc"
  printf '#!/bin/sh\nexec zig ar "$@"\n' > "$P/bin/zar"
  printf '#!/bin/sh\nexec zig ranlib "$@"\n' > "$P/bin/zranlib"
  chmod +x "$P/bin/zcc" "$P/bin/zar" "$P/bin/zranlib"
  CC_BIN="$P/bin/zcc"; AR_BIN="$P/bin/zar"; RANLIB_BIN="$P/bin/zranlib"
  HOST_ARG="--host=$ARCH-linux"
fi
export CC="$CC_BIN" AR="$AR_BIN" RANLIB="$RANLIB_BIN"
export PKG_CONFIG_PATH="$P/lib/pkgconfig"
echo "$CC_BIN" > "$P/cc.txt"

# CA bundle path gets baked into curl
if [ -n "${PREFIX:-}" ] && [ -f "$PREFIX/etc/tls/cert.pem" ]; then
  CA="$PREFIX/etc/tls/cert.pem"
else
  CA=/etc/ssl/certs/ca-certificates.crt
fi

fetch() { # url dirname
  f="$SRC/$(basename "$1")"
  if [ ! -f "$f" ]; then
    if command -v curl >/dev/null; then curl -fL "$1" -o "$f"; else wget -O "$f" "$1"; fi
  fi
  [ -d "$SRC/$2" ] || tar -xzf "$f" -C "$SRC"
}

if [ ! -f "$P/lib/libz.a" ]; then
  echo "==> zlib $ZLIB_VER"
  fetch "https://github.com/madler/zlib/releases/download/v$ZLIB_VER/zlib-$ZLIB_VER.tar.gz" "zlib-$ZLIB_VER"
  (cd "$SRC/zlib-$ZLIB_VER" && ./configure --static --prefix="$P" && make -j"$JOBS" && make install)
fi

if [ ! -f "$P/lib/libssl.a" ] || [ ! -f "$P/lib/libcrypto.a" ]; then
  echo "==> openssl $OPENSSL_VER (slow)"
  fetch "https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VER/openssl-$OPENSSL_VER.tar.gz" "openssl-$OPENSSL_VER"
  (cd "$SRC/openssl-$OPENSSL_VER" && ./Configure "$OSSL" no-shared no-dso no-tests \
     --prefix="$P" --libdir=lib && make -j"$JOBS" && make install_sw)
fi

if [ ! -f "$P/lib/libcares.a" ]; then
  echo "==> c-ares $CARES_VER"
  fetch "https://github.com/c-ares/c-ares/releases/download/v$CARES_VER/c-ares-$CARES_VER.tar.gz" "c-ares-$CARES_VER"
  (cd "$SRC/c-ares-$CARES_VER" && ./configure $HOST_ARG --disable-shared --enable-static \
     --disable-tests --prefix="$P" && make -j"$JOBS" && make install)
fi

if [ ! -f "$P/lib/libcurl.a" ] || [ ! -f "$P/include/curl/curl.h" ]; then
  echo "==> curl $CURL_VER"
  fetch "https://curl.se/download/curl-$CURL_VER.tar.gz" "curl-$CURL_VER"
  (cd "$SRC/curl-$CURL_VER" && ./configure $HOST_ARG --disable-shared --enable-static \
     --prefix="$P" --with-openssl="$P" --with-zlib="$P" --enable-ares="$P" \
     --with-ca-bundle="$CA" \
     --without-nghttp2 --without-nghttp3 --without-ngtcp2 --without-libssh2 \
     --without-libpsl --without-libidn2 --without-brotli --without-zstd \
     --disable-ldap --disable-docs --disable-manual \
   && make -j"$JOBS" && make install)
fi

echo "==> deps ready in $P"
