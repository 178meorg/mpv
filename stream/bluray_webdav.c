/* Per-disc read-only WebDAV callbacks for libbluray. */
#include <errno.h>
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
#include "common/msg.h"
#include "misc/thread_tools.h"
#include "osdep/timer.h"
#include "osdep/threads.h"
#include "options/m_config.h"
#include "stream/network.h"
#include "stream/stream.h"

struct disc {
    struct stream *stream;
    struct mp_network_opts *opts;
    char *root, *query;
    const char *proxy;
    mp_mutex curl_lock;
    mp_mutex image_lock;
    CURL *idle_curl;
};

// One idle handle retains the connection cache between requests on this disc.
// Overlapping callbacks borrow independent handles without serializing I/O.
static CURL *borrow_curl(struct disc *disc)
{
    mp_mutex_lock(&disc->curl_lock);
    CURL *curl = disc->idle_curl;
    disc->idle_curl = NULL;
    mp_mutex_unlock(&disc->curl_lock);
    return curl ? curl : curl_easy_init();
}

static void return_curl(struct disc *disc, CURL *curl)
{
    curl_easy_reset(curl);
    mp_mutex_lock(&disc->curl_lock);
    CURL *previous = disc->idle_curl;
    disc->idle_curl = curl;
    mp_mutex_unlock(&disc->curl_lock);
    if (previous)
        curl_easy_cleanup(previous);
}

static void destroy_disc(void *ptr)
{
    struct disc *disc = ptr;
    if (disc->idle_curl)
        curl_easy_cleanup(disc->idle_curl);
    mp_mutex_destroy(&disc->image_lock);
    mp_mutex_destroy(&disc->curl_lock);
}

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

static bool read_decimal(const char **cursor, int64_t *value)
{
    if (**cursor < '0' || **cursor > '9')
        return false;
    errno = 0;
    char *end;
    intmax_t number = strtoimax(*cursor, &end, 10);
    if (errno == ERANGE || number > INT64_MAX)
        return false;
    *cursor = end;
    *value = number;
    return true;
}

static size_t receive_header(char *data, size_t size, size_t count, void *opaque)
{
    struct transfer *t = opaque;
    size_t bytes = size * count;
    if (bytes >= 14 && !strncasecmp(data, "Content-Range:", 14)) {
        t->total = -1;
        char line[128];
        if (bytes >= sizeof(line) || memchr(data, 0, bytes))
            return bytes;
        memcpy(line, data, bytes);
        line[bytes] = 0;
        const char *p = line + 14;
        p += strspn(p, " \t");
        if (strncasecmp(p, "bytes ", 6))
            return bytes;
        p += 6;
        int64_t start, end, total;
        if (read_decimal(&p, &start) && *p++ == '-' &&
            read_decimal(&p, &end) && *p++ == '/' &&
            read_decimal(&p, &total) && p[strspn(p, " \t\r\n")] == 0 &&
            start <= end && end < total) {
            t->start = start;
            t->end = end;
            t->total = total;
        }
    }
    return bytes;
}

static int cancelled(void *opaque, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
    struct disc *disc = opaque;
    return mp_cancel_test(disc->stream->cancel);
}

static bool transient_error(CURLcode result, long status)
{
    if (status >= 300)
        return status == 408 || status == 502 || status == 503 || status == 504;
    switch (result) {
    case CURLE_COULDNT_CONNECT:
    case CURLE_OPERATION_TIMEDOUT:
    case CURLE_PARTIAL_FILE:
    case CURLE_RECV_ERROR:
    case CURLE_SEND_ERROR:
    case CURLE_GOT_NOTHING:
    case CURLE_HTTP2_STREAM:
        return true;
    default:
        return false;
    }
}

static bool perform_request(struct disc *disc, CURL *curl, const char *url,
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
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, range ? "GET" : "PROPFIND");
    curl_easy_setopt(curl, CURLOPT_RANGE, range);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_PROXY, disc->proxy);
    double seconds = disc->opts->timeout > 0 ? disc->opts->timeout : 15;
    long timeout_ms = seconds >= INT_MAX / 1000.0 ? INT_MAX
                      : MPMAX(1L, (long)(seconds * 1000));
    if (curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms) != CURLE_OK) {
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, NULL);
        goto error;
    }
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, cancelled);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, disc);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, t);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, receive_header);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, t);
    bool ok = false;
    for (int attempt = 0; attempt < 3 && !mp_cancel_test(disc->stream->cancel); attempt++) {
        t->length = 0;
        t->start = t->end = t->total = -1;
        curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, (long)(attempt > 0));
        CURLcode result = curl_easy_perform(curl);
        long status = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        // Without Content-Length a premature EOF can look successful to curl.
        if (result == CURLE_OK && range && status == 206 && t->start >= 0 &&
            t->end >= t->start && t->end < t->total &&
            (int64_t)t->length < t->end - t->start + 1)
            result = CURLE_PARTIAL_FILE;
        ok = result == CURLE_OK && status == (range ? 206 : 207);
        if (ok || attempt == 2 || !transient_error(result, status))
            break;
        MP_VERBOSE(disc->stream, "WebDAV retry %d/2 (HTTP %ld, %s)\n",
                   attempt + 1, status, curl_easy_strerror(result));
        double delay = 0.25 * (attempt + 1);
        if (disc->stream->cancel)
            mp_cancel_wait(disc->stream->cancel, delay);
        else
            mp_sleep_ns(MP_TIME_S_TO_NS(delay));
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, NULL);
    curl_slist_free_all(headers);
    return ok;
error:
    curl_slist_free_all(headers);
    return false;
}

static bool request(struct disc *disc, const char *url, const char *range,
                    struct transfer *transfer)
{
    CURL *curl = borrow_curl(disc);
    if (!curl)
        return false;
    bool ok = perform_request(disc, curl, url, range, transfer);
    return_curl(disc, curl);
    return ok;
}

// Only libbluray-relative names can be appended to the approved disc root.
static char *child_url(void *parent, struct disc *disc, const char *path, bool directory)
{
    char *url = talloc_strdup(parent, disc->root);
    while (*path) {
#ifdef _WIN32
        // libbluray uses native separators even for its virtual filesystem.
        const char *slash = strpbrk(path, "/\\");
#else
        const char *slash = strchr(path, '/');
#endif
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
    char *url;
    struct transfer cache;
    int64_t pos, size;
    bool media;
    double fetch_seconds;
};

static bool refill(struct dav_file *f, int64_t pos)
{
    struct transfer *t = &f->cache;
    size_t window = 64 * 1024;
    if (f->media) {
        window = 2 * 1024 * 1024;
        if (t->length && pos == t->end + 1) {
            double timeout = f->disc->opts->timeout;
            window = t->limit;
            if (f->fetch_seconds < (timeout > 0 ? timeout : 15) / 4)
                window = MPMIN(window * 2, 8 * 1024 * 1024);
        }
    }
    int64_t length = window;
    if (f->size >= 0)
        length = MPMIN(length, f->size - pos);
    size_t capacity = ta_get_size(t->body);
    if ((size_t)length > capacity) {
        char *body = ta_realloc_size(f, t->body, length);
        if (body)
            t->body = body;
        else if (capacity)
            length = capacity;
        else
            return false;
    }
    t->limit = length;
    int64_t last = pos + (length - 1);
    char range[64];
    snprintf(range, sizeof(range), "%"PRId64"-%"PRId64, pos, last);
    double started = mp_time_sec();
    if (!request(f->disc, f->url, range, t) || t->start != pos ||
        t->total <= pos || (f->size >= 0 && f->size != t->total) ||
        t->end != (last < t->total ? last : t->total - 1) ||
        t->end - t->start + 1 != (int64_t)t->length) {
        t->length = 0;
        return false;
    }
    f->fetch_seconds = mp_time_sec() - started;
    f->size = t->total;
    return true;
}

static int64_t file_read(BD_FILE_H *api, uint8_t *out, int64_t len)
{
    struct dav_file *f = api->internal;
    int64_t done = 0;
    int64_t pos = f->pos;
    while (done < len && pos < f->size) {
        if (mp_cancel_test(f->disc->stream->cancel)) return -1;
        if (!f->cache.length || pos < f->cache.start ||
            pos - f->cache.start >= (int64_t)f->cache.length) {
            if (!refill(f, pos)) return -1;
        }
        size_t offset = pos - f->cache.start;
        int64_t amount = f->cache.length - offset;
        if (amount > len - done) amount = len - done;
        memcpy(out + done, f->cache.body + offset, amount);
        pos += amount;
        done += amount;
    }
    f->pos = pos;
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
    talloc_free(f);
}

static BD_FILE_H *open_file(void *opaque, const char *path)
{
    struct dav_file *f = talloc_zero(NULL, struct dav_file);
    f->api = (BD_FILE_H){.internal=f, .read=file_read, .close=file_close, .seek=file_seek, .tell=file_tell};
    f->disc = opaque;
    f->size = -1;
    f->url = child_url(f, opaque, path, false);
    const char *ext = strrchr(path, '.');
    f->media = ext && !strcasecmp(ext, ".m2ts");
    if (f->url && refill(f, 0)) return &f->api;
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
    bool ok = url && request(opaque, url, NULL, &t);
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

static int read_image_blocks(void *opaque, void *buf, int lba, int blocks)
{
    struct dav_file *f = opaque;
    const int sector = 2048;
    if (lba < 0 || blocks < 0 || (size_t)blocks > SIZE_MAX / sector)
        return -1;
    mp_mutex_lock(&f->disc->image_lock);
    f->pos = (int64_t)lba * sector;
    int64_t bytes = file_read(&f->api, buf, (int64_t)blocks * sector);
    mp_mutex_unlock(&f->disc->image_lock);
    return bytes < 0 ? -1 : bytes / sector;
}

int lzc_open_webdav_disc(BLURAY *bd, struct stream *stream, const char *url,
                         const char *proxy, bool image)
{
    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)) return 0;
    size_t n = strcspn(url, "?");
    if (!n || (!image && url[n - 1] != '/') || strchr(url, '#')) return 0;
    struct disc *d = talloc_zero(stream, struct disc);
    mp_mutex_init(&d->curl_lock);
    mp_mutex_init(&d->image_lock);
    talloc_set_destructor(d, destroy_disc);
    d->root = talloc_strndup(d, url, n);
    d->query = talloc_strdup(d, url + n);
    d->stream = stream;
    d->opts = mp_get_config_group(d, stream->global, &mp_network_conf);
    d->proxy = proxy && proxy[0] ? talloc_strdup(d, proxy) : d->opts->http_proxy;
    if (image) {
        struct dav_file *f = talloc_zero(d, struct dav_file);
        f->api.internal = f;
        f->disc = d;
        f->url = talloc_strdup(f, url);
        f->size = -1;
        if (!refill(f, 0) || f->size % 2048)
            return 0;
        f->media = true;
        return bd_open_stream(bd, f, read_image_blocks);
    }
    return bd_open_files(bd, d, open_dir, open_file);
}
