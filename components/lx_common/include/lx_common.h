/* Small helpers shared by launcher components. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define LX_PRODUCT_NAME      "H@N-Chimera"
#define LX_LAUNCHER_VERSION  "0.43.0-hn1"
#define LX_ABI_STRING        "2.0-preview"

/* Online sources (the one place to set them). Empty = none built in: the launcher then
 * uses the URL in /sd/update/ota_url.txt (update manifest) or /sd/update/apps_url.txt
 * (Store/Community catalogue); plain http:// works, e.g. a PC on the local network.
 * Never put an access token here or in those files. */
#define LX_UPDATE_MANIFEST_URL ""
#define LX_APP_CATALOGUE_URL   ""

#ifdef __cplusplus
extern "C" {
#endif

/* Standard CRC-32 (IEEE 802.3, same as zlib/binascii.crc32).
 * Chain calls by passing the previous result as `crc`; start with 0. */
uint32_t lx_crc32(uint32_t crc, const void *data, size_t len);

#ifdef __cplusplus
}
#endif
