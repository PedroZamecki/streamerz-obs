#!/usr/bin/env bash
# Signs a release: writes SHA256SUMS for every file in the folder and SHA256SUMS.sig, a base64 Ed25519
# signature over it. Streamerz installs only files from a list signed by the key it pins for this
# repository, so this refuses a key that isn't the one in release-key.pub.
#   COMPONENT_SIGNING_KEY (PKCS#8 PEM) scripts/sign.sh <folder>
set -euo pipefail
: "${COMPONENT_SIGNING_KEY:?the signing key is not set}"
root=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
(umask 077; printf '%s\n' "$COMPONENT_SIGNING_KEY" > "$work/key.pem")
openssl pkey -in "$work/key.pem" -pubout -outform DER | tail -c 32 | base64 -w0 | tr '+/' '-_' | tr -d '=' > "$work/public"
if [ "$(cat "$work/public")" != "$(tr -d '[:space:]' < "$root/release-key.pub")" ]; then
  echo "this key is not the one Streamerz trusts" >&2; exit 1
fi
cd "$1"
rm -f SHA256SUMS SHA256SUMS.sig
LC_ALL=C sha256sum -- * > "$work/SHA256SUMS"
openssl pkeyutl -sign -rawin -inkey "$work/key.pem" -in "$work/SHA256SUMS" -out "$work/signature"
openssl pkey -in "$work/key.pem" -pubout -out "$work/public.pem"
openssl pkeyutl -verify -rawin -pubin -inkey "$work/public.pem" -in "$work/SHA256SUMS" -sigfile "$work/signature" > /dev/null
cp "$work/SHA256SUMS" SHA256SUMS
base64 -w0 "$work/signature" > SHA256SUMS.sig
echo "Signed $(wc -l < SHA256SUMS) files"
