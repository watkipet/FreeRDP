# Sourced by the build scripts, in this folder: reads site.conf, and fills in the *.in files.
[ -f site.conf ] || { echo "copy site.conf.example to site.conf and fill it in"; exit 1; }
. ./site.conf
[[ ${DOMAIN:-} =~ ^[a-z0-9-]+(\.[a-z0-9-]+)+$ ]] || { echo "site.conf: DOMAIN has to be a DNS name in lower case"; exit 1; }
REALM=$(printf %s "$DOMAIN" | tr a-z A-Z)
: "${WORK:=$HOME/rdp-gate-build}" "${CMAKE:=cmake}" "${NINJA:=ninja}" "${PKG_CONFIG:=pkg-config}"
# where the package puts the service. It is compiled into the programs, which look for optional files there: only root
# may be able to write to it. The build only stages its files in FREERDP_INSTALL, which has to end in PREFIX.
PREFIX=/usr/local/rdp-gate
: "${FREERDP_INSTALL:=$WORK/stage$PREFIX}" "${FREERDP_BUILD:=$WORK/build}" "${DEPS:=$WORK/deps}" "${CLIENT_BUILD:=$WORK/build-client}"
: "${KRB5:=$WORK/deps-krb5}" "${KRB5_BUILD:=$WORK/build-krb5}" "${SIGNING:=$WORK/signing}" "${LICENSES:=$WORK/licenses}"
: "${FREERDP_SRC:=$(cd ../../../..; pwd)}"
# fill FILE.in > FILE
fill() { sed -e "s/@DOMAIN@/$DOMAIN/g" -e "s/@DOMAIN_RE@/${DOMAIN//./\\\\.}/g" -e "s/@REALM@/$REALM/g" -e "s/@VERSION@/${V:-}/g" "$1"; }
