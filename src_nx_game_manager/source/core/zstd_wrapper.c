#include "zstd_wrapper.h"

#include <stdlib.h>

#define ZSTD_STATIC_LINKING_ONLY

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#define ZSTDLIB_VISIBLE static
#define ZSTDLIB_HIDDEN  static
#include "zstd.h"
#include "zstd.inc"
#pragma GCC diagnostic pop

struct NxZstdStream {
    ZSTD_DStream *dstream;
};

NxZstdStream *nx_zstd_stream_create(void) {
    NxZstdStream *st = (NxZstdStream *)calloc(1, sizeof(NxZstdStream));
    if (!st) return NULL;
    st->dstream = ZSTD_createDStream();
    if (!st->dstream) {
        free(st);
        return NULL;
    }
    ZSTD_initDStream(st->dstream);
    return st;
}

void nx_zstd_stream_free(NxZstdStream *st) {
    if (!st) return;
    if (st->dstream) {
        ZSTD_freeDStream(st->dstream);
        st->dstream = NULL;
    }
    free(st);
}

bool nx_zstd_stream_reset(NxZstdStream *st) {
    if (!st || !st->dstream) return false;
    size_t rc = ZSTD_DCtx_reset(st->dstream, ZSTD_reset_session_only);
    return !ZSTD_isError(rc);
}

bool nx_zstd_stream_decompress(NxZstdStream *st,
                               const void *in_buf, size_t in_size, size_t *in_pos,
                               void *out_buf, size_t out_size, size_t *out_pos,
                               bool *out_frame_done,
                               const char **out_err_name) {
    if (out_frame_done) *out_frame_done = false;
    if (out_err_name)   *out_err_name   = NULL;
    if (!st || !st->dstream || !in_pos || !out_pos) return false;

    ZSTD_inBuffer  zin  = { in_buf,  in_size,  *in_pos  };
    ZSTD_outBuffer zout = { out_buf, out_size, *out_pos };

    size_t ret = ZSTD_decompressStream(st->dstream, &zout, &zin);
    *in_pos  = zin.pos;
    *out_pos = zout.pos;

    if (ZSTD_isError(ret)) {
        if (out_err_name) *out_err_name = ZSTD_getErrorName(ret);
        return false;
    }
    if (ret == 0 && out_frame_done) {
        *out_frame_done = true;
    }
    return true;
}

size_t nx_zstd_decompress_block(NxZstdStream *st,
                                void *dst, size_t dst_cap,
                                const void *src, size_t src_size,
                                const char **out_err_name) {
    if (out_err_name) *out_err_name = NULL;
    if (!st || !st->dstream || !dst || !src) return (size_t)-1;

    size_t ret = ZSTD_decompressDCtx(st->dstream, dst, dst_cap, src, src_size);
    if (ZSTD_isError(ret)) {
        if (out_err_name) *out_err_name = ZSTD_getErrorName(ret);
        return (size_t)-1;
    }
    return ret;
}
