#!/bin/sh
set -e
cd "$(dirname "$0")"
commit=dde773cf8d663e69f7de0bf2cfda9c534fd113cb
cache=$HOME/.cache/clove-build
into=$HOME/.local/bin
rust=1.89

fail() {
	echo "$1" >&2
	exit 1
}

[ "$(id -u)" != 0 ] || fail "run this as yourself, not as root. it only writes into your home folder"
missing=
for tool in cc make pkg-config git cargo rustc protoc; do
	command -v $tool >/dev/null || missing="$missing $tool"
done
for lib in openssl expat opus libpulse-simple; do
	pkg-config --exists $lib 2>/dev/null || missing="$missing $lib"
done
if [ "$missing" ]; then
	echo "clove can't be built yet, this is missing:$missing" >&2
	. /etc/os-release 2>/dev/null || true
	case " $ID $ID_LIKE " in
	*" debian "*|*" ubuntu "*)
		get="sudo apt install build-essential pkg-config git rustup protobuf-compiler libssl-dev libexpat1-dev libopus-dev libpulse-dev && rustup default stable" ;;
	*" fedora "*)
		get="sudo dnf install gcc make pkgconf-pkg-config git cargo rust protobuf-compiler openssl-devel expat-devel opus-devel pulseaudio-libs-devel" ;;
	*" arch "*)
		get="sudo pacman -S --needed base-devel git rust protobuf openssl expat opus libpulse" ;;
	*" gentoo "*)
		get="sudo emerge -n dev-vcs/git dev-lang/rust dev-libs/protobuf dev-libs/openssl dev-libs/expat media-libs/opus media-libs/libpulse" ;;
	*)
		fail "install that with the program your linux uses for it, then run this again" ;;
	esac
	fail "this gets all of it, then run this again:
  $get"
fi
pkg-config --atleast-version=3.2 openssl || fail "openssl is too old, clove needs 3.2 or newer"
have=$(rustc --version | cut -d ' ' -f 2)
[ "$(printf '%s\n' "$rust" "${have%%-*}" | sort -V | head -n 1)" = "$rust" ] ||
	fail "rust is too old, clove needs $rust and this is $have. rustup has a newer one: rustup default stable"

if [ ! -d "$cache/pq-omemo-2" ]; then
	echo "getting the encryption library from github"
	mkdir -p "$cache"
	git clone -q https://github.com/resonchat-org/pq-omemo-2 "$cache/pq-omemo-2"
fi
git -C "$cache/pq-omemo-2" checkout -q $commit
tool=$(rustup show active-toolchain 2>/dev/null | cut -d ' ' -f 1)
echo "building the encryption library, the first time takes some minutes"
(cd "$cache/pq-omemo-2/go/rust" && RUSTUP_TOOLCHAIN=$tool cargo rustc -q --release --crate-type staticlib --target-dir "$cache/target")
echo "building clove"
make -s -C core clove clove-screen
mkdir -p "$into"
install -m 755 core/clove core/clove-screen "$into"
echo "clove is installed in $into"
command -v i2pd >/dev/null || echo "for i2p servers and calls over i2p, also install i2pd and start it. a normal server works without it"
case ":$PATH:" in
*":$into:"*) echo "type clove to start it" ;;
*) echo "type $into/clove to start it" ;;
esac
