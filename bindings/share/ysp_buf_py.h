/* ysp_buf_py.h - a caller's buffer, read in place (the Python extensions)
 *
 * Not a library header: the Python extensions include it after Python.h,
 * built with Py_LIMITED_API 0x030B0000 or later (PyObject_GetBuffer,
 * PyBuffer_Release and Py_buffer are in the Limited API from 3.11).
 *
 *   ysp_pbuf_get(o, b)  exports o's buffer with its format, shape and
 *       strides (PyBUF_FULL_RO, what memoryview(o) asks for). -1 with
 *       CPython's TypeError when o is not a buffer.
 *   ysp_pbuf_c(b, align)  b->p: the bytes in C order. A C-contiguous
 *       buffer whose address is a multiple of align is read in place; any
 *       other view (flipped, transposed, sliced, PIL-style suboffsets) or a
 *       misaligned one is copied once, into PyMem memory. So the inputs that
 *       memoryview.tobytes() took still go in, and only they pay a copy.
 *       Not PyBuffer_ToContiguous (except for suboffsets): for a 1-D view
 *       with a step it allocates a second buffer as large as the copy.
 *   ysp_pbuf_to(b, dst)  the b->n bytes in C order into the caller's dst
 *       (one copy, for memory that outlives the call).
 *   ysp_pbuf_bytes(o, b)  what PyBytes_FromObject(o) gave, as b->p and
 *       b->n: a buffer through ysp_pbuf_c(b, 1); anything else (an
 *       iterable of ints) through PyBytes_FromObject, as before.
 *   ysp_pbuf_release(b)  the copy freed, the export released. Safe on a
 *       zeroed or released ysp_pbuf.
 *
 * Hold the export only while the C call reads the memory: while it is held
 * a bytearray cannot resize, and the reader must not keep the pointer
 * after the release. A call that releases the GIL reads memory that another
 * thread may write meanwhile; a copy was a snapshot, this is not.
 *
 * Every function is static, marked unused for GCC and Clang: a module
 * calls some of them. Public domain / MIT-0, as the headers.
 */
#ifndef YSP_BUF_PY_H
#define YSP_BUF_PY_H

#include <stdint.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#define YSP_PBUF_FN static __attribute__((unused))
#else
#define YSP_PBUF_FN static
#endif

typedef struct ysp_pbuf {
    Py_buffer   v;      /* the export; v.obj is NULL when none is held */
    PyObject*   bytes;  /* ysp_pbuf_bytes() of a non-buffer, else NULL */
    char*       copy;   /* the C-order copy, else NULL                 */
    const char* p;      /* the bytes in C order (after ysp_pbuf_c)     */
    Py_ssize_t  n;      /* their count                                 */
} ysp_pbuf;

YSP_PBUF_FN int ysp_pbuf_get(PyObject* o, ysp_pbuf* b) {
    memset(b, 0, sizeof *b);
    if (PyObject_GetBuffer(o, &b->v, PyBUF_FULL_RO) < 0) {
        b->v.obj = NULL;
        return -1;
    }
    b->n = b->v.len;
    return 0;
}

/* The item format without a native or little-endian marker in front ('@',
 * '=', '<'), which change nothing on the platforms these build for. An
 * exporter that gives no format means unsigned bytes. */
YSP_PBUF_FN const char* ysp_pbuf_format(const ysp_pbuf* b) {
    const char* f = b->v.format ? b->v.format : "B";
    if (f[0] == '@' || f[0] == '=' || f[0] == '<') f++;
    return f;
}

/* v's items in C order into dst, by its strides. Not PyBuffer_ToContiguous:
 * for a view whose last dimension is strided (a 1-D slice with a step) it
 * allocates a second buffer as large as the copy. The trailing dimensions
 * that are contiguous among themselves are copied as one block. */
YSP_PBUF_FN void ysp_pbuf__gather(char* dst, const Py_buffer* v) {
    Py_ssize_t idx[PyBUF_MAX_NDIM], blk = v->itemsize, cnt = 1, st = 0, j;
    int nd = v->ndim, outer = nd, k;
    while (outer > 0 && v->strides[outer - 1] == blk) blk *= v->shape[--outer];
    if (outer == nd && nd > 0) {   /* the last dimension is strided: item by item */
        cnt = v->shape[nd - 1];
        st = v->strides[nd - 1];
        outer = nd - 1;
    }
    for (k = 0; k < outer; k++) idx[k] = 0;
    for (;;) {
        const char* p = (const char*)v->buf;
        for (k = 0; k < outer; k++) p += idx[k] * v->strides[k];
        if (cnt == 1) {
            memcpy(dst, p, (size_t)blk);
        } else {
            switch (blk) {
            case 1: for (j = 0; j < cnt; j++) dst[j] = p[j * st]; break;
            case 2: for (j = 0; j < cnt; j++) memcpy(dst + 2 * j, p + j * st, 2); break;
            case 4: for (j = 0; j < cnt; j++) memcpy(dst + 4 * j, p + j * st, 4); break;
            case 8: for (j = 0; j < cnt; j++) memcpy(dst + 8 * j, p + j * st, 8); break;
            default: for (j = 0; j < cnt; j++) memcpy(dst + blk * j, p + j * st, (size_t)blk); break;
            }
        }
        dst += blk * cnt;
        for (k = outer - 1; k >= 0; k--) {
            if (++idx[k] < v->shape[k]) break;
            idx[k] = 0;
        }
        if (k < 0) return;
    }
}

YSP_PBUF_FN int ysp_pbuf_c(ysp_pbuf* b, size_t align) {
    if (PyBuffer_IsContiguous(&b->v, 'C') && (align < 2 || ((uintptr_t)b->v.buf % align) == 0)) {
        b->p = (const char*)b->v.buf;
        return 0;
    }
    /* PyMem memory is aligned for any scalar type */
    b->copy = (char*)PyMem_Malloc(b->n > 0 ? (size_t)b->n : 1);
    if (!b->copy) {
        PyErr_NoMemory();
        return -1;
    }
    if (b->n > 0 && b->v.strides && !b->v.suboffsets) ysp_pbuf__gather(b->copy, &b->v);
    else if (PyBuffer_ToContiguous(b->copy, &b->v, b->n, 'C') < 0) return -1;
    b->p = b->copy;
    return 0;
}

YSP_PBUF_FN int ysp_pbuf_to(const ysp_pbuf* b, void* dst) {
    if (b->n == 0) return 0;
    if (PyBuffer_IsContiguous(&b->v, 'C')) memcpy(dst, b->v.buf, (size_t)b->n);
    else if (b->v.strides && !b->v.suboffsets) ysp_pbuf__gather((char*)dst, &b->v);
    else return PyBuffer_ToContiguous(dst, &b->v, b->n, 'C');
    return 0;
}

YSP_PBUF_FN void ysp_pbuf_release(ysp_pbuf* b) {
    PyMem_Free(b->copy);
    b->copy = NULL;
    Py_CLEAR(b->bytes);
    if (b->v.obj) PyBuffer_Release(&b->v);
    b->v.obj = NULL;
    b->p = NULL;
}

YSP_PBUF_FN int ysp_pbuf_bytes(PyObject* o, ysp_pbuf* b) {
    if (PyObject_CheckBuffer(o)) {
        if (ysp_pbuf_get(o, b) < 0) return -1;
        if (ysp_pbuf_c(b, 1) < 0) {
            ysp_pbuf_release(b);
            return -1;
        }
        return 0;
    }
    memset(b, 0, sizeof *b);
    if (!(b->bytes = PyBytes_FromObject(o))) return -1;
    b->p = PyBytes_AsString(b->bytes);
    b->n = PyBytes_Size(b->bytes);
    return 0;
}

#endif
