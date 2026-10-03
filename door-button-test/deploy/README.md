# Button HTTPS route preparation

Prepared against the inspected `unifi-tools` nginx site on 2026-10-02.
The candidate is not a generic replacement: the installer refuses an unexpected
host, site target, changed original file, or altered candidate checksum.

Only a marked block is added to the existing HTTPS server for `home.grace`.
Removing that block reproduces the original file's SHA-256 exactly:
`eb57250faa50e02368f0019cfea31b1efd2d1441ae2922e0620a88a51ce9e30e`.

- Exact state path: GET/HEAD only; exact toggle path: POST only.
- Only source IP `10.7.100.65` is allowed; all others (including localhost) denied.
- Backend bearer-token authentication still applies. No credentials in these files.
- Other `/api/button/` paths return 404, not the homepage fallback.
- Proxy forwards to localhost:5001 without cache or automatic upstream retries.
- Existing homepage, CA download, certificate, and HTTP redirect remain unchanged.

Copy both files into one private temporary directory on production, inspect
them, then run `sudo bash /absolute/staging/path/install-https.sh` there.
Enter sudo credentials in the user's own terminal, never in chat.
The script checks nginx before mutation, saves the original under a root-only
`/var/backups/unifi-button-https.*` directory, installs the candidate, validates
nginx, and reloads it. Validation/reload failures trigger restoration and reload
of the backup. It does not restart the door service or send API commands.

Local shell syntax and exact preservation checks passed. The user installed the
candidate successfully on 2026-10-02; nginx validation/reload succeeded. Original
backup: `/var/backups/unifi-button-https.o07Cmy/original.conf`. Read-only checks
confirmed the candidate hash, active nginx and door services, trusted HTTPS
homepage 200, denied localhost state request 403, and backend unauthenticated
state request 401. Board-originated authenticated HTTPS testing remains pending.

After installation, verify nginx active, TLS hostname/chain, and a GET-only
request from a non-button source returning 403. An unauthenticated GET from
the physical button should return backend 401, then a credentialed GET should
return fresh door state. Do not test POST/toggle until explicitly authorized.
Firmware must trust the existing private root CA and validate `home.grace`;
do not disable certificate verification.

This route's IP restriction does NOT firewall direct port 5001. Existing human
routes on that port are unauthenticated; management-network firewall controls
still need verification before production button integration. Keep the button's
DHCP reservation and verify its VLAN can resolve `home.grace` and reach TCP443.
