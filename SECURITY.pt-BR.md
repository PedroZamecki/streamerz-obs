# Segurança

Avise um problema em particular com **Security > Report a vulnerability** neste repositório. Por favor, não abra uma
issue pública para isso.

Só o último lançamento recebe suporte. O Streamerz só instala um lançamento quando o `SHA256SUMS` dele está assinado pela
chave em `release-key.pub`. Para conferir você mesmo:

```sh
(printf '\x30\x2a\x30\x05\x06\x03\x2b\x65\x70\x03\x21\x00'; tr '_-' '/+' < release-key.pub | tr -d '\n' | sed 's/$/=/' | base64 -d) > key.der
base64 -d SHA256SUMS.sig > signature
openssl pkeyutl -verify -rawin -pubin -keyform DER -inkey key.der -in SHA256SUMS -sigfile signature
sha256sum -c SHA256SUMS
```
