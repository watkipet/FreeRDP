#!/bin/bash
# Root. Says whether the remote desktop service is ready, and what is still to do. Changes nothing.
[ "$(id -u)" = 0 ] || { echo "run it with sudo"; exit 2; }
export PATH=/usr/bin:/bin:/usr/sbin:/sbin; r=0
ok() { echo "ok      $*"; }; todo() { echo "TO DO   $*"; r=1; }
listens() { netstat -an -p tcp | grep LISTEN | grep -q "\.$1 "; }
for j in rdp-gate rdp-kerberos; do launchctl print system/local.$j >/dev/null 2>&1 && ok "$j is loaded" || todo "$j isn't loaded: install the package again"; done
listens 3389 && ok "answers on port 3389" || todo "nothing answers on port 3389: see /Library/Logs/rdp-gate.log"
listens 5900 && ok "Screen Sharing is on" || todo "switch on Screen Sharing (System Settings > General > Sharing): without it nobody who is logged out can connect"
dscl . -read /Computers/localhost KerberosServices 2>/dev/null | grep -qw TERMSRV && ok "macOS registers TERMSRV for this Mac in Active Directory" || todo "TERMSRV isn't among this Mac's Kerberos services: install the package again"
n=$(dscl . -read /Groups/rdp-users GroupMembership 2>/dev/null | wc -w); g=$(dscl . -read /Groups/rdp-users NestedGroups 2>/dev/null | wc -w)
[ $((n + g)) -gt 0 ] && ok "rdp-users has members" || todo "nobody may connect yet: sudo dseditgroup -o edit -a NAME -t user rdp-users"
B=/usr/local/rdp-gate/bin/rdp-session
for s in "kTCCServiceScreenCapture|Screen & System Audio Recording" "kTCCServiceAccessibility|Accessibility"; do
  if v=$(sqlite3 -readonly "/Library/Application Support/com.apple.TCC/TCC.db" "select auth_value from access where client='$B' and service='${s%%|*}'" 2>/dev/null); then
    [ "$v" = 2 ] && ok "permission: ${s#*|}" || todo "allow $B in System Settings > Privacy & Security > ${s#*|}"
  else echo "?       can't read the permission here; look in System Settings > Privacy & Security > ${s#*|} for $B"; fi
done
exit $r
