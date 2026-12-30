#!/bin/bash
# Usage: ./install.sh [folder] | ./install.sh --uninstall
# Without a folder it asks for one. Run without sudo; only setcap needs root.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"

app=quick-access-remap
helper=$app-helper
default=$HOME/.local/bin
# The launcher entry always goes where KDE looks. It also records the app's folder.
entry=${XDG_DATA_HOME:-$HOME/.local/share}/applications/$app.desktop

die() { echo "$*" >&2; exit 1; }

[[ $(id -u) != 0 ]] || die 'Run this without sudo. It asks for your password when needed.'

previous=
if [[ -f $entry ]]; then
	previous=$(sed -n "s|^Exec=\"\(/.*\)/$app\"\$|\1|p" "$entry")
fi

if [[ ${1-} == --uninstall ]]; then
	folder=${previous:-$default}
	rm -f -- "$folder/$app" "$folder/$helper" "$entry"
	echo "Removed from $folder"
	exit
fi

[[ -x build/$app && -x build/$helper ]] || die 'Run "make" first.'

if [[ $# -gt 0 ]]; then
	folder=$1
else
	read -erp "Install folder (leave blank for $default): " folder || true
fi
folder=${folder:-$default}
[[ $folder == '~' || $folder == '~/'* ]] && folder=$HOME${folder:1}
folder=$(realpath -m -- "$folder")
case $folder in
	*[\"\`\$\\%]*) die 'The folder name cannot contain any of: " ` $ \ %' ;;
	"$PWD/build") die 'Pick a folder other than build/.' ;;
esac

install -Dm755 -t "$folder" "build/$app" "build/$helper"
echo 'Giving the helper its kernel permissions (needs sudo):'
sudo setcap cap_bpf,cap_perfmon=ep "$folder/$helper" ||
	die "Could not set permissions on $folder/$helper, so the remap will not work from there."
if findmnt -no OPTIONS -T "$folder" | grep -qw nosuid; then
	echo "Warning: $folder is on a nosuid drive, which ignores those permissions. Pick another folder."
fi

mkdir -p "$(dirname "$entry")"
while IFS= read -r line; do
	[[ $line == Exec=* ]] && line="Exec=\"$folder/$app\""
	printf '%s\n' "$line"
done < $app.desktop > "$entry"

if [[ -n $previous && $previous != "$folder" ]]; then
	rm -f -- "$previous/$app" "$previous/$helper"
	echo "Removed the old copy from $previous"
fi
echo "Installed. Start it from the KDE launcher, or run: \"$folder/$app\""
