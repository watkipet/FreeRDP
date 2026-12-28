#!/bin/bash
# Root. Removes the remote desktop service from the Mac, with the list of who may connect (the group rdp-users).
main() {
  [ "$(id -u)" = 0 ] || { echo "run it with sudo"; exit 2; }
  export PATH=/usr/bin:/bin:/usr/sbin:/sbin
  launchctl bootout system/local.rdp-gate; launchctl bootout system/local.rdp-kerberos; launchctl bootout system/local.rdp-screens 2>/dev/null
  for i in $(ps -axo uid=,comm= | awk '$2 ~ /\/Finder$/ {print $1}' | sort -u); do launchctl bootout gui/$i/local.rdp-session; done
  B=/usr/local/rdp-gate/bin/rdp-session
  if sqlite3 "/Library/Application Support/com.apple.TCC/TCC.db" "delete from access where client='$B'" 2>/dev/null; then killall -9 tccd
  else echo "Remove rdp-session yourself in System Settings > Privacy & Security: Screen & System Audio Recording, and Accessibility."; fi
  rm -f /Library/LaunchDaemons/local.rdp-gate.plist /Library/LaunchDaemons/local.rdp-kerberos.plist /Library/LaunchDaemons/local.rdp-screens.plist /var/run/rdp-kerberos.sock /var/run/rdp-screens.sock /var/run/rdp-screens.lock /Library/LaunchAgents/local.rdp-session.plist /Library/Logs/rdp-gate.log
  rm -rf /usr/local/rdp-gate /var/db/rdp-gate /var/db/rdp-sessions
  dseditgroup -o edit -d rdp-users -t group com.apple.access_screensharing; dseditgroup -o delete rdp-users
  dscl . -delete /Users/_rdpgate; dscl . -delete /Groups/_rdpgate
  dscl . -delete /Computers/localhost KerberosServices TERMSRV   # macOS then removes the name from Active Directory
  pkgutil --pkg-info local.rdp-gate.pkg >/dev/null 2>&1 && pkgutil --forget local.rdp-gate.pkg
  exit 0
}
main
