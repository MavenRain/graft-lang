/* The discovery files that `langc serve` gives at its free GET routes
   (S12 U2, Q-S12-4). gen/assets.c writes build/assets.c from the repository
   files llms.txt, docs/openapi.yaml, .well-known/ai-donate.json and
   server.json at build time, so the command reads no file at run time and
   serves the exact bytes. */
#ifndef LANG_ASSETS_H
#define LANG_ASSETS_H

#include <stddef.h>

extern const unsigned char asset_llms[];
extern const size_t asset_llms_len;
extern const unsigned char asset_openapi[];
extern const size_t asset_openapi_len;
extern const unsigned char asset_donate[];
extern const size_t asset_donate_len;
extern const unsigned char asset_server[];
extern const size_t asset_server_len;

#endif
