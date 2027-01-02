#!/bin/sh
set -e
from=https://github.com/zygerria/clove/releases/latest/download
name=clove-linux-x86_64
into=$HOME/.local/bin

fail() {
	echo "$1" >&2
	exit 1
}

[ "$(id -u)" != 0 ] || fail "run this as yourself, not as root. it only writes into your home folder"
[ "$(uname -s) $(uname -m)" = "Linux x86_64" ] ||
	fail "the finished programs are only for linux on x86_64. install.sh builds clove yourself"
for tool in curl tar sha256sum mktemp; do
	command -v $tool >/dev/null || fail "this needs $tool, install it first"
done

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
echo "getting clove from github"
for file in $name.tar.gz $name.tar.gz.sha256; do
	curl -fsSL --proto '=https' --proto-redir '=https' -o $file "$from/$file" ||
		fail "could not get $from/$file"
done
sha256sum -c --quiet $name.tar.gz.sha256 || fail "the download is broken, nothing was installed"
tar -xzf $name.tar.gz

need=$(ldd $name/clove $name/clove-screen 2>&1 | grep 'not found' || true)
if [ "$need" ]; then
	echo "$need" >&2
	. /etc/os-release 2>/dev/null || true
	case " $ID $ID_LIKE " in
	*" debian "*|*" ubuntu "*) get="sudo apt install libssl3t64 libexpat1 libopus0 libpulse0" ;;
	*" fedora "*) get="sudo dnf install openssl-libs expat opus pulseaudio-libs" ;;
	*" arch "*) get="sudo pacman -S --needed openssl expat opus libpulse" ;;
	*" gentoo "*) get="sudo emerge -n dev-libs/openssl dev-libs/expat media-libs/opus media-libs/libpulse" ;;
	*) get="openssl 3.2 or newer, expat, opus and libpulse" ;;
	esac
	fail "clove can't start here yet, nothing was installed. it needs:
  $get
if it still says that afterwards, your system is too old for the finished programs, install.sh may work"
fi

mkdir -p "$into"
for file in clove clove-screen; do
	install -m 755 $name/$file "$into/.$file.new"
	mv -f "$into/.$file.new" "$into/$file"
done
echo "clove is installed in $into"
command -v i2pd >/dev/null || echo "for i2p servers and calls over i2p, also install i2pd and start it. a normal server works without it"
case ":$PATH:" in
*":$into:"*) echo "start it with: clove" ;;
*) echo "start it with: $into/clove" ;;
esac
