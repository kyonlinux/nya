# keep makepkg's $srcdir away from ./src or it will eat the actual source :3
if [[ -z ${BUILDDIR:-} || ${BUILDDIR} -ef ${startdir} ]]; then
  BUILDDIR="$startdir/.makepkg-build"
fi

# ask every fresh makepkg run; export so the fakeroot re-exec doesn't ask again
if [[ -n ${NYA_VARIANT:-} ]]; then
  _nya_variant="$NYA_VARIANT"
elif [[ -t 0 && -r /dev/tty ]]; then
  printf 'build [i]mperative or [d]eclarative nya? [i] ' >/dev/tty
  IFS= read -r _nya_variant </dev/tty
else
  _nya_variant=imp
fi
case "$_nya_variant" in
  d|dec|declarative) _nya_variant=dec ;;
  *) _nya_variant=imp ;;
esac
export NYA_VARIANT="$_nya_variant"

if [[ $_nya_variant == dec ]]; then
  _nya_pkg=declarative
else
  _nya_pkg=imperative
fi

pkgbase=nya
pkgname="nya-$_nya_pkg"
pkgver=6.1.0
pkgrel=1
pkgdesc="A pacman-compatible feature packed lightweight package manager written in C ($_nya_pkg build)"
arch=('x86_64' 'aarch64')
url="https://github.com/adachiPPP/nya"
license=('custom')
options=('!debug')
depends=('curl' 'zlib' 'zstd' 'xz')
if [[ $_nya_variant == dec ]]; then
  depends+=('lua')
  conflicts=('nya-imperative')
else
  conflicts=('nya-declarative')
fi
makedepends=('pkg-config' 'lua')
source=()
sha256sums=()

build() {
  cd "$startdir"
  make VARIANT="$_nya_variant" BIN="build/nya-$_nya_variant"
}

check() {
  cd "$startdir"
  make test
}

package() {
  cd "$startdir"
  install -Dm755 "build/nya-$_nya_variant" "$pkgdir/usr/bin/nya"
}
