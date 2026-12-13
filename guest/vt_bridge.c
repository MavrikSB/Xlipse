// SPDX-License-Identifier: GPL-3.0-or-later
typedef unsigned long Size;
typedef void *Ref;
typedef struct { long value; int scale; unsigned flags; long epoch; } Time;
typedef struct { Time duration, pts, dts; } Timing;
typedef struct {
    Ref session;
    Size width, height, y_stride, uv_stride;
    Ref y, uv;
    long pts_us;
    unsigned force, idr;
    Size bytes, sps_len, pps_len;
    unsigned char sps[1024], pps[1024];
} Frame;
_Static_assert(sizeof(Frame) == 2144, "vt_bridge.h ABI");

#define API(ret, addr, ...) ((ret (*)(__VA_ARGS__))(Size)(addr))
#define KEY(addr) (*(Ref *)(Size)(addr))
#define RELEASE(ref) API(void, 0x180601c70, Ref)(ref)

static inline __attribute__((always_inline)) long bridge(Size op, Ref data, Size n) {
    register Size x0 __asm__("x0") = op;
    register Ref x1 __asm__("x1") = data;
    register Size x2 __asm__("x2") = n;
    register Size nr __asm__("x16") = 0x7f10;
    __asm__ volatile("svc #0x80" : "+r"(x0), "+r"(x1) : "r"(x2), "r"(nr) : "memory", "cc");
    return (long)x0;
}

int vt_screen_encode(Ref session, Ref image, Time pts, Time duration, Ref options, Ref source, Ref context) {
    Frame f;
    Ref block = 0, format = 0, sample = 0;
    if (!image || !context || API(unsigned, 0x1b0f1abc0, Ref)(image) != 0x34323066)
        goto software;
    f.session = session;
    f.width = API(Size, 0x1b0f2107c, Ref)(image);
    f.height = API(Size, 0x1b0f210d4, Ref)(image);
    f.force = options && API(unsigned char, 0x180644f44, Ref, Ref)(options, KEY(0x1e0a16970));
    f.pts_us = pts.scale > 0 ? (pts.value / pts.scale) * 1000000 +
        (pts.value % pts.scale) * 1000000 / pts.scale : 0;
    if (API(int, 0x1b0f320e0, Ref, Size)(image, 1)) goto software;
    f.y = API(Ref, 0x1b0f31e30, Ref, Size)(image, 0);
    f.uv = API(Ref, 0x1b0f31e30, Ref, Size)(image, 1);
    f.y_stride = API(Size, 0x1b0f3281c, Ref, Size)(image, 0);
    f.uv_stride = API(Size, 0x1b0f3281c, Ref, Size)(image, 1);
    long result = bridge(0, &f, sizeof(f));
    API(int, 0x1b0f32164, Ref, Size)(image, 1);
    if (result) goto software;

    if (API(int, 0x18eeb9704, Ref, Ref, Size, Ref, Ref, Size, Size, unsigned, Ref *)
            (0, 0, f.bytes, 0, 0, 0, f.bytes, 1, &block)) goto fail;
    Ref address;
    if (API(int, 0x18eeb9ae8, Ref, Size, Size *, Size *, Ref *)(block, 0, 0, 0, &address) ||
        bridge(1, address, f.bytes)) goto fail;
    Ref sets[] = { f.sps, f.pps };
    Size sizes[] = { f.sps_len, f.pps_len };
    if (API(int, 0x18f054424, Ref, Size, Ref *, Size *, int, Ref *)
            (0, 2, sets, sizes, 4, &format)) goto fail;
    Timing timing = { duration, pts, pts };
    if (API(int, 0x18eec8bd4, Ref, Ref, Ref, long, long, Timing *, long, Size *, Ref *)
            (0, block, format, 1, 1, &timing, 1, &f.bytes, &sample)) goto fail;
    if (!f.idr) {
        Ref array = API(Ref, 0x18eecdc20, Ref, unsigned char)(sample, 1);
        Ref attrs = array ? API(Ref, 0x180621120, Ref, long)(array, 0) : 0;
        if (!attrs) goto fail;
        API(void, 0x180623f54, Ref, Ref, Ref)(attrs, KEY(0x1e0a1cf00), KEY(0x1e01940c8));
    }
    API(void, 0x1974700e0, Ref, Ref, int, unsigned, Ref)(context, source, 0, 0, sample);
    RELEASE(sample);
    RELEASE(format);
    RELEASE(block);
    return 0;
fail:
    bridge(2, session, sample ? 4 : format ? 3 : block ? 2 : 1);
    if (sample) RELEASE(sample);
    if (format) RELEASE(format);
    if (block) RELEASE(block);
software: {
    int status = API(int, 0x18e948918, Ref, Ref, Time, Time, Ref, Ref, Ref)
        (session, image, pts, duration, options, source, 0);
    if (!status) API(int, 0x19811e0a0, Ref, Time)(session, pts);
    return status;
}
}
