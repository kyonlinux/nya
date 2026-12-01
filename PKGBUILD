pkgname=nya
pkgver=6.1.0
pkgrel=1
pkgdesc="A pacman-compatible feature packed lightweight package manager written in C, with AUR, nix searching and flatpak support"
arch=('x86_64' 'aarch64')
url="https://github.com/adachiPPP/nya"
license=('custom')
depends=('curl' 'zlib' 'zstd' 'xz' 'lua')
makedepends=('pkg-config')
source=()
sha256sums=()

choose_variant() {
  local v="${NYA_VARIANT:-}"
  if [ -z "$v" ]; then
    if [ -t 0 ] && [ -r /dev/tty ]; then
      printf 'build [i]mperative or [d]eclarative nya? [i] ' >/dev/tty
      IFS= read -r v </dev/tty
    fi
  fi
  case "$v" in
    d|dec|declarative) printf 'dec\n' ;;
    *) printf 'imp\n' ;;
  esac
}

build() {
  cd "$startdir"
  v=$(choose_variant)
  printf '%s\n' "$v" > .nya-variant
  make VARIANT="$v"
}

check() {
  cd "$startdir"
  make test
}

package() {
  cd "$startdir"
  v=$(cat .nya-variant 2>/dev/null || printf 'imp')
  make VARIANT="$v"
  install -Dm755 nya "$pkgdir/usr/bin/nya"
}
