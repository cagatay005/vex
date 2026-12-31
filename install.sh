#!/bin/sh
# Installs the latest vex release for Linux x86-64:
#
#   curl -fsSL https://raw.githubusercontent.com/cagatay005/vex/main/install.sh | sh
#
# The archive is checked against the release's SHA-256 list. VEX_INSTALL_DIR changes the
# target directory (default: ~/.local/bin).
set -eu

main() {
    base="https://github.com/cagatay005/vex/releases/latest/download"
    dir="${VEX_INSTALL_DIR:-$HOME/.local/bin}"

    if [ "$(uname -s)" != Linux ] || [ "$(uname -m)" != x86_64 ]; then
        echo "vex: there is no build for $(uname -s) $(uname -m), only for Linux and Windows on x86-64" >&2
        exit 1
    fi
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT

    fetch SHA256SUMS.txt
    file=$(sed -n 's/^[0-9a-f]*[ *]*\(vex-.*-linux-x86_64\.tar\.gz\)$/\1/p' "$tmp/SHA256SUMS.txt")
    if [ -z "$file" ]; then
        echo "vex: the release has no Linux build" >&2
        exit 1
    fi
    fetch "$file"
    if ! (cd "$tmp" && grep -F "$file" SHA256SUMS.txt | sha256sum -c - > /dev/null); then
        echo "vex: the checksum of $file is wrong; nothing was installed" >&2
        exit 1
    fi

    tar -xzf "$tmp/$file" -C "$tmp"
    mkdir -p "$dir"
    install -m 755 "$tmp/${file%.tar.gz}/vex" "$dir/vex"
    echo "Installed $("$dir/vex" --version) to $dir/vex"
    case ":$PATH:" in
        *":$dir:"*) ;;
        *) echo "Add it to your PATH:  export PATH=\"$dir:\$PATH\"" ;;
    esac
}

fetch() {
    if command -v curl > /dev/null; then
        curl -fsSL "$base/$1" -o "$tmp/$1"
    else
        wget -q "$base/$1" -O "$tmp/$1"
    fi
}

main # at the end, so that a download cut short runs nothing
