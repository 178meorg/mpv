#pragma once

#include <stdbool.h>
#include <libbluray/bluray.h>

struct stream;
int lzc_open_webdav_disc(BLURAY *bd, struct stream *stream, const char *url,
                         const char *proxy, bool image);
