# QRCode (vendored)

ricmoo/QRCode 0.0.1 (https://github.com/ricmoo/QRCode, MIT, see LICENSE.txt),
vendored because its `qrcode.h` typedefs `bool`/`true`/`false` for C, which
GCC 15's default C23 rejects. The only change: that typedef block now includes
`<stdbool.h>`.
