/* Per-disc read-only WebDAV callbacks for libbluray. */
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <curl/curl.h>
#include "bluray_webdav.h"
#include <libbluray/filesystem.h>
#include <libxml/parser.h>
#include <libxml/tree.h>

#include "mpv_talloc.h"
#include "misc/thread_tools.h"
#include "options/m_config.h"
#include "stream/network.h"
#include "stream/stream.h"

struct disc {
    struct stream *stream;
    struct mp_network_opts *opts;
    char *root, *query;
};

struct transfer {
    char *body;
    size_t length, limit;
    int64_t start, end, total;
};

static size_t receive_body(char *data, size_t size, size_t count, void *opaque)
{
    struct transfer *t = opaque;
    if (size && count > (t->limit - t->length) / size)
        return 0;
    size_t bytes = size * count;
    memcpy(t->body + t->length, data, bytes);
    t->length += bytes;
    return bytes;
}

static size_t receive_header(char *data, size_t size, size_t count, void *opaque)
{
    struct transfer *t = opaque;
    size_t bytes = size * count;
    if (bytes > 14 && bytes < 128 && !strncasecmp(data, "Content-Range:", 14)) {
        char line[128];
        memcpy(line, data, bytes);
        line[bytes] = 0;
        if (sscanf(line + 14, " bytes %"SCNd64"-%"SCNd64"/%"SCNd64,
                   &t->start, &t->end, &t->total) != 3)
            t->total = -1;
    }
    return bytes;
}

static int cancelled(void *opaque, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    struct disc *disc = opaque;
    return mp_cancel_test(disc->stream->cancel);
}

static bool request(struct disc *disc, CURL *curl, const char *url,
                    const char *range, struct transfer *t)
{
    struct curl_slist *headers = NULL;
    char **fields = disc->opts->http_header_fields;
    for (int i = 0; fields && fields[i]; i++) {
        if (strpbrk(fields[i], "\r\n"))
            goto error;
        struct curl_slist *next = curl_slist_append(headers, fields[i]);
        if (!next) goto error;
        headers = next;
    }
    if (!range) {
        struct curl_slist *next = curl_slist_append(headers, "Depth: 1");
        if (!next) goto error;
        headers = next;
    }
    curl_easy_reset(curl); // Reuse connection, clear previous request settings.
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, range ? "GET" : "PROPFIND");
    curl_easy_setopt(curl, CURLOPT_RANGE, range);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_PROXY, disc->opts->http_proxy);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)((disc->opts->timeout > 0 ? disc->opts->timeout : 15) * 1000));
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancelled);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, disc);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, t);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, receive_header);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, t);
    t->length = 0;
    t->total = -1;
    CURLcode result = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, NULL);
    curl_slist_free_all(headers);
    return result == CURLE_OK && status == (range ? 206 : 207);
error:
    curl_slist_free_all(headers);
    return false;
}

// Only libbluray-relative names can be appended to the approved disc root.
static char *child_url(void *parent, struct disc *disc, const char *path, bool directory)
{
    char *url = talloc_strdup(parent, disc->root);
    while (*path) {
        const char *slash = strchr(path, '/');
        size_t n = slash ? (size_t)(slash - path) : strlen(path);
        if (!n || n > 255 || (n == 1 && *path == '.') ||
            (n == 2 && !memcmp(path, "..", 2)) || memchr(path, '\\', n))
            return NULL;
        char *escaped = curl_easy_escape(NULL, path, n);
        if (!escaped) return NULL;
        url = talloc_asprintf_append(url, "%s", escaped);
        curl_free(escaped);
        if (!slash) break;
        url = talloc_asprintf_append(url, "/");
        path = slash + 1;
    }
    if (directory && url[strlen(url) - 1] != '/')
        url = talloc_asprintf_append(url, "/");
    return talloc_asprintf_append(url, "%s", disc->query);
}

struct dav_file {
    BD_FILE_H api;
    struct disc *disc;
    CURL *curl;
    char *url;
    struct transfer cache;
    int64_t pos, size;
};

static bool refill(struct dav_file *f)
{
    int64_t length = (int64_t)f->cache.limit;
    if (f->size >= 0 && length > f->size - f->pos)
        length = f->size - f->pos;
    int64_t last = f->pos + (length - 1);
    char range[64];
    snprintf(range, sizeof(range), "%"PRId64"-%"PRId64, f->pos, last);
    struct transfer *t = &f->cache;
    if (!request(f->disc, f->curl, f->url, range, t) || t->start != f->pos ||
        t->total <= f->pos || (f->size >= 0 && f->size != t->total) ||
        t->end != (last < t->total ? last : t->total - 1) ||
        t->end - t->start + 1 != (int64_t)t->length) {
        t->length = 0;
        return false;
    }
    f->size = t->total;
    return true;
}

static int64_t file_read(BD_FILE_H *api, uint8_t *out, int64_t len)
{
    struct dav_file *f = api->internal;
    int64_t done = 0;
    while (done < len && f->pos < f->size) {
        if (mp_cancel_test(f->disc->stream->cancel)) return -1;
        if (f->pos < f->cache.start || f->pos - f->cache.start >= (int64_t)f->cache.length) {
            if (!refill(f)) return -1;
        }
        size_t offset = f->pos - f->cache.start;
        int64_t amount = f->cache.length - offset;
        if (amount > len - done) amount = len - done;
        memcpy(out + done, f->cache.body + offset, amount);
        f->pos += amount;
        done += amount;
    }
    return done;
}

static int64_t file_seek(BD_FILE_H *api, int64_t offset, int32_t origin)
{
    struct dav_file *f = api->internal;
    int64_t base;
    switch (origin) {
    case SEEK_SET: base = 0; break;
    case SEEK_CUR: base = f->pos; break;
    case SEEK_END: base = f->size; break;
    default: return -1;
    }
    if (offset < -base || offset > f->size - base) return -1;
    return f->pos = base + offset;
}

static int64_t file_tell(BD_FILE_H *api) { return ((struct dav_file *)api->internal)->pos; }
static void file_close(BD_FILE_H *api)
{
    struct dav_file *f = api->internal;
    if (f->curl) curl_easy_cleanup(f->curl);
    talloc_free(f);
}

static BD_FILE_H *open_file(void *opaque, const char *path)
{
    struct dav_file *f = talloc_zero(NULL, struct dav_file);
    f->api = (BD_FILE_H){.internal=f, .read=file_read, .close=file_close, .seek=file_seek, .tell=file_tell};
    f->disc = opaque;
    f->size = -1;
    f->url = child_url(f, opaque, path, false);
    f->curl = curl_easy_init();
    const char *ext = strrchr(path, '.');
    f->cache.limit = ext && !strcasecmp(ext, ".m2ts") ? 2 * 1024 * 1024 : 64 * 1024;
    f->cache.body = talloc_size(f, f->cache.limit);
    if (f->url && f->curl && refill(f)) return &f->api;
    file_close(&f->api);
    return NULL;
}

struct dav_dir {
    BD_DIR_H api;
    char **names;
    size_t count, next;
};

static int dir_read(BD_DIR_H *api, BD_DIRENT *entry)
{
    struct dav_dir *d = api->internal;
    if (d->next == d->count) return 1;
    strcpy(entry->d_name, d->names[d->next++]);
    return 0;
}
static void dir_close(BD_DIR_H *api) { talloc_free(api->internal); }

static bool dav_node(xmlNode *node, const char *name)
{
    return node && node->type == XML_ELEMENT_NODE && node->ns &&
        xmlStrEqual(node->ns->href, BAD_CAST "DAV:") && xmlStrEqual(node->name, BAD_CAST name);
}

static BD_DIR_H *open_dir(void *opaque, const char *path)
{
    struct dav_dir *d = talloc_zero(NULL, struct dav_dir);
    d->api = (BD_DIR_H){.internal=d, .read=dir_read, .close=dir_close};
    void *tmp = talloc_new(d);
    char *url = child_url(tmp, opaque, path, true);
    struct transfer t = {.limit = 4 * 1024 * 1024};
    t.body = talloc_size(tmp, t.limit);
    CURL *curl = curl_easy_init();
    bool ok = curl && url && request(opaque, curl, url, NULL, &t);
    if (curl) curl_easy_cleanup(curl);
    xmlDoc *doc = ok ? xmlReadMemory(t.body, t.length, NULL, NULL, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING) : NULL;
    xmlNode *root = doc ? xmlDocGetRootElement(doc) : NULL;
    ok = dav_node(root, "multistatus") && !doc->intSubset;
    if (ok) {
        char *dirpath = strchr(strstr(url, "://") + 3, '/');
        char *decoded = curl_easy_unescape(NULL, dirpath, strcspn(dirpath, "?"), NULL);
        size_t prefix = decoded ? strlen(decoded) : 0;
        for (xmlNode *r = root->children; prefix && r; r = r->next) {
            if (!dav_node(r, "response")) continue;
            for (xmlNode *h = r->children; h; h = h->next) {
                if (!dav_node(h, "href")) continue;
                xmlChar *text = xmlNodeGetContent(h);
                if (!text) continue;
                char *href = (char *)text;
                // Absolute hrefs contribute only their path. All requests use the disc origin.
                if (!strncmp(href,"https://",8) || !strncmp(href,"http://",7))
                    href = strchr(strstr(href, "://") + 3, '/');
                int n = 0;
                char *full = href ? curl_easy_unescape(NULL, href, strcspn(href, "?#"), &n) : NULL;
                if (full && strlen(full) == (size_t)n && !strncmp(full, decoded, prefix)) {
                    char *name = full + prefix;
                    size_t len = strlen(name);
                    if (len && name[len - 1] == '/') name[--len] = 0;
                    if (len && len < sizeof(((BD_DIRENT *)0)->d_name) && !strpbrk(name, "/\\") && strcmp(name,".") && strcmp(name,"..")) {
                        d->names = talloc_realloc(d, d->names, char *, d->count + 1);
                        d->names[d->count++] = talloc_strdup(d, name);
                    }
                }
                curl_free(full);
                xmlFree(text);
            }
        }
        curl_free(decoded);
    }
    if (doc) xmlFreeDoc(doc);
    talloc_free(tmp);
    if (ok) return &d->api;
    dir_close(&d->api);
    return NULL;
}

int lzc_open_webdav_disc(BLURAY *bd, struct stream *stream, const char *url)
{
    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) return 0;
    size_t n = strcspn(url, "?");
    if (!n || url[n - 1] != '/' || strchr(url, '#')) return 0;
    struct disc *d = talloc_zero(stream, struct disc);
    d->root = talloc_strndup(d, url, n);
    d->query = talloc_strdup(d, url + n);
    d->stream = stream;
    d->opts = mp_get_config_group(d, stream->global, &mp_network_conf);
    return bd_open_files(bd, d, open_dir, open_file);
}
