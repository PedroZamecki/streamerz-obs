# Security

Report a problem privately with **Security > Report a vulnerability** on this repository. Please don't open a
public issue for it.

Only the latest release is supported. Streamerz installs a release only when its `SHA256SUMS` is signed by the
key in `release-key.pub`. To check one yourself:

```sh
(printf '\x30\x2a\x30\x05\x06\x03\x2b\x65\x70\x03\x21\x00'; tr '_-' '/+' < release-key.pub | tr -d '\n' | sed 's/$/=/' | base64 -d) > key.der
base64 -d SHA256SUMS.sig > signature
openssl pkeyutl -verify -rawin -pubin -keyform DER -inkey key.der -in SHA256SUMS -sigfile signature
sha256sum -c SHA256SUMS
```
