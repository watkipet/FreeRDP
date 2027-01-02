#!/bin/bash
# Signs the server, or another program, with a self-signed certificate kept in its own keychain, so that the
# privacy permissions (keyed to the certificate) survive a rebuild. build.sh runs it.
set -euo pipefail
umask 077
cd "$(dirname "$0")"; . ./settings.sh; cd "$OLDPWD"
D=$SIGNING; K=$D/freerdp-signing.keychain-db; PW=$D/keychain-password; CN="FreeRDP local signing"
# usage: sign.sh [FILE IDENTIFIER [ENTITLEMENTS]]     leaves IDENTIFIER.csreq and IDENTIFIER.txt in signing/
B=${1:-$FREERDP_INSTALL/bin/freerdp-shadow-cli}; ID=${2:-local.freerdp.shadow-4k}
B=$(cd "$(dirname "$B")"; pwd)/$(basename "$B")
E=ent.plist; [ -z "${3:-}" ] || E=$(cd "$(dirname "$3")"; pwd)/$(basename "$3")
mkdir -p "$D"; cd "$D"
if [ ! -f "$K" ]; then
  /usr/bin/openssl rand -hex 24 > "$PW"; P=$(cat "$PW")
  printf '[req]\ndistinguished_name=dn\nx509_extensions=e\nprompt=no\n[dn]\nCN=%s\n[e]\nbasicConstraints=critical,CA:false\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=critical,codeSigning\n' "$CN" > req.cnf
  /usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -config req.cnf -keyout key.pem -out cert.pem 2>/dev/null
  /usr/bin/openssl pkcs12 -export -inkey key.pem -in cert.pem -name "$CN" -out id.p12 -passout file:"$PW"
  # commands on stdin: the password is not in the process list
  printf 'create-keychain -p %s "%s"\nset-keychain-settings "%s"\nunlock-keychain -p %s "%s"\nimport id.p12 -k "%s" -P %s -T /usr/bin/codesign\nset-key-partition-list -S apple-tool:,apple: -s -k %s "%s"\n' \
    "$P" "$K" "$K" "$P" "$K" "$K" "$P" "$P" "$K" | security -i > import.log 2>&1 || { cat import.log; exit 1; }
  rm -f key.pem id.p12 req.cnf
fi
printf 'unlock-keychain -p %s "%s"\n' "$(cat "$PW")" "$K" | security -i
H=$(/usr/bin/openssl x509 -in cert.pem -noout -fingerprint -sha1 | cut -d= -f2 | tr -d :)
# codesign only finds an identity through the search list: add this keychain while signing
OLD=(); while IFS= read -r l; do l=${l#*\"}; OLD+=("${l%\"*}"); done < <(security list-keychains -d user)
trap 'security list-keychains -d user -s "${OLD[@]}"; security lock-keychain "$K"' EXIT
security list-keychains -d user -s "${OLD[@]}" "$K"
# hardened runtime: no DYLD_INSERT_LIBRARIES. Our own libraries have no Apple team, so they need the entitlement.
printf '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>com.apple.security.cs.disable-library-validation</key><true/></dict></plist>' > ent.plist
codesign -f -s "$H" --keychain "$K" -o runtime --entitlements "$E" -i "$ID" "$B"
codesign --verify --strict -v "$B"; codesign -d -r- "$B" 2>/dev/null | sed 's/^designated => //' > "$ID.txt"
csreq -r "$ID.txt" -b "$ID.csreq"; cat "$ID.txt"; echo "csreq $(wc -c < $ID.csreq) bytes"
