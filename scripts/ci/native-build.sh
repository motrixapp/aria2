#!/usr/bin/env bash
# Used only by ci.yml. Release builds use their own pinned toolchains.
set -euo pipefail

case "$COMPILER" in
  clang)    cxx=clang++ ;;
  clang-*)  cxx="clang++-${COMPILER#clang-}" ;;
  gcc-*)    cxx="g++-${COMPILER#gcc-}" ;;
  *) echo "Unknown compiler: $COMPILER" >&2; exit 1 ;;
esac

# Homebrew CppUnit targets libc++. The supplementary macOS GNU build
# uses libstdc++ and runs the executable contracts instead of linking it.
mac_gnu=false
if [[ $RUNNER_OS == macOS && $COMPILER == gcc-* ]]; then
  mac_gnu=true
fi

case "$TLS_BACKEND" in
  openssl) tls_dev=libssl-dev; flags=(--with-openssl --without-gnutls) ;;
  gnutls)  tls_dev=libgnutls28-dev; flags=(--with-gnutls --without-openssl) ;;
  *) echo "Unknown TLS backend: $TLS_BACKEND" >&2; exit 1 ;;
esac
case "$BT_MODE" in
  without-bt) flags+=(--disable-bittorrent) ;;
  with-bt) ;;
  *) echo "Unknown BitTorrent mode: $BT_MODE" >&2; exit 1 ;;
esac

install_macos_ccache() {
  # The upstream universal archive also covers Intel hosts where Homebrew
  # may fall back to compiling ccache and its dependencies from source.
  local version=4.14.4
  local digest=de1429cbcd37d761c5b01153aa99f6f7df7b9a6796d0bd6661bea72782954c72
  local archive="$RUNNER_TEMP/ccache-darwin.tar.gz" bin="$RUNNER_TEMP/ccache-bin"
  curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 --max-time 90 \
    "https://github.com/ccache/ccache/releases/download/v$version/ccache-$version-darwin.tar.gz" \
    -o "$archive"
  echo "$digest  $archive" | shasum -a 256 -c -
  mkdir -p "$bin"
  tar -xzf "$archive" -C "$bin" --strip-components=1 "ccache-$version-darwin/ccache"
  "$bin/ccache" --version
  echo "$bin" >> "$GITHUB_PATH"
}

case "$1" in
  setup)
    if [[ $RUNNER_OS == Linux ]]; then
      packages=(autoconf automake autopoint libtool pkg-config ccache
                "$tls_dev" libc-ares-dev libsqlite3-dev libssh2-1-dev
                libcppunit-dev libexpat1-dev zlib1g-dev)
      # Use the versioned compilers from the runner image when present.
      if ! command -v "$cxx" >/dev/null; then
        if [[ $COMPILER == gcc-* ]]; then
          packages+=("$cxx")
        else
          packages+=("$COMPILER")
        fi
      fi
      if [[ $COMPILER == clang-* ]]; then
        runtime=$("$COMPILER" --print-file-name="libclang_rt.asan-$(uname -m).a" 2>/dev/null || true)
        if [[ ! -f $runtime ]]; then
          packages+=("libclang-rt-${COMPILER#clang-}-dev")
        fi
      fi
      sudo apt-get -o Acquire::Retries=3 update
      sudo apt-get -o Acquire::Retries=3 install -y --no-install-recommends "${packages[@]}"
    else
      prefix=$(brew --prefix)
      packages=(gettext openssl@3 libssh2 c-ares sqlite autoconf automake pkgconf libtool)
      if ! "$mac_gnu"; then
        packages+=(cppunit)
      fi
      # With Sphinx installed, make check generates the Russian man page
      # using GNU sed's single-line insert syntax.
      if command -v sphinx-build >/dev/null; then
        packages+=(gnu-sed)
        echo "$prefix/opt/gnu-sed/libexec/gnubin" >> "$GITHUB_PATH"
      fi
      missing=()
      for package in "${packages[@]}"; do
        if [[ ! -d $prefix/opt/$package ]]; then
          missing+=("$package")
        fi
      done
      if (( ${#missing[@]} )); then
        HOMEBREW_NO_AUTO_UPDATE=1 brew install "${missing[@]}"
      fi
      echo "$prefix/opt/gettext/bin" >> "$GITHUB_PATH"
      install_macos_ccache
    fi
    "$COMPILER" --version
    "$cxx" --version
    echo "CCACHE_DIR=$RUNNER_TEMP/aria2-ccache" >> "$GITHUB_ENV"
    ;;
  configure)
    # The restored directory includes earlier jobs' counters. Report only
    # this job's requests, keeping the cached objects intact.
    ccache --zero-stats
    if [[ $RUNNER_OS == macOS ]]; then
      openssl_prefix=$(brew --prefix openssl@3)
      export PKG_CONFIG_PATH="$openssl_prefix/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
      flags+=(--without-appletls --disable-nls)
    fi
    export CC="ccache $COMPILER" CXX="ccache $cxx"
    export CFLAGS="-O1 -g1" CXXFLAGS="-O1 -g1"
    if ! "$mac_gnu"; then
      pkg-config --print-errors --exists 'cppunit >= 1.10.2'
      export CPPFLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"
      export LDFLAGS="-fsanitize=address,undefined"
    fi
    autoreconf -i
    ./configure --with-sqlite3 --with-libcares "${flags[@]}"
    ;;
  build)
    jobs=$(nproc 2>/dev/null || sysctl -n hw.ncpu)
    if "$mac_gnu"; then
      make -j"$jobs" all
    else
      make -j"$jobs" check
      # A missing optional test dependency must not silently pass CI.
      test -s test/aria2c.log
    fi
    ;;
  *) echo "Expected setup, configure or build" >&2; exit 1 ;;
esac
