#!/usr/bin/env bash
# Prepared for unifi-tools only. No application restart or door API calls.
set -Eeuo pipefail
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
umask 077

if [[ $EUID -ne 0 ]]; then
    echo "Run with sudo on unifi-tools." >&2
    exit 1
fi
if [[ $(hostname) != unifi-tools ]]; then
    echo "Wrong host; refusing to install." >&2
    exit 1
fi

target=/etc/nginx/sites-available/home.grace
expected_original=eb57250faa50e02368f0019cfea31b1efd2d1441ae2922e0620a88a51ce9e30e
expected_candidate=07753383ea6d8c6ffadeae7b98ddc55cf469006f226cc8621eedade3bd4129fe
source_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)

if [[ ! -f $target || -L $target ]]; then
    echo "Unexpected target type; refusing to install." >&2
    exit 1
fi
if [[ $(readlink -f /etc/nginx/sites-enabled/home.grace) != "$target" ]]; then
    echo "Unexpected enabled-site target; refusing to install." >&2
    exit 1
fi
current=$(sha256sum "$target" | cut -d ' ' -f 1)
if [[ $current == "$expected_candidate" ]]; then
    nginx -t
    systemctl reload nginx
    echo "This exact configuration is already installed; validated and reloaded."
    exit 0
fi
if [[ $current != "$expected_original" ]]; then
    echo "The live configuration has changed since inspection. STOP; ask for a fresh review." >&2
    exit 1
fi
nginx -t

# Root-only staging and backup, outside nginx's included configuration paths.
work_dir=$(mktemp -d /var/backups/unifi-button-https.XXXXXX)
install -o root -g root -m 600 "$source_dir/home.grace.conf" "$work_dir/candidate.conf"
if [[ $(sha256sum "$work_dir/candidate.conf" | cut -d ' ' -f 1) != "$expected_candidate" ]]; then
    echo "Candidate checksum mismatch; live configuration was not touched." >&2
    exit 1
fi
cp -p -- "$target" "$work_dir/original.conf"
echo "Backup: $work_dir/original.conf"

rollback() {
    trap - ERR INT TERM
    echo "Installation failed; restoring original site configuration." >&2
    if cp -p -- "$work_dir/original.conf" "$target" && nginx -t && systemctl reload nginx; then
        echo "Original configuration restored and reloaded." >&2
    else
        echo "ATTENTION: automatic recovery failed. Original is at $work_dir/original.conf" >&2
    fi
    exit 1
}
trap rollback ERR INT TERM
install -o root -g root -m 644 "$work_dir/candidate.conf" "$target"
nginx -t
systemctl reload nginx
systemctl is-active --quiet nginx
trap - ERR INT TERM
echo "SUCCESS: button HTTPS routes installed; nginx reloaded. Door service unchanged."
echo "Backup retained: $work_dir/original.conf"
