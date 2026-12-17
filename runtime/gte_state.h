/* The GTE's registers (gte.c); here for the few that the 3DS build reads and writes without a call. */
#pragma once
#include <stdint.h>
#include <string.h>

typedef struct {
    int16_t m[3][3];                 /* [row][column] */
} GteMatrix;

typedef struct {
    /* Control registers (cop2r32-63) */
    GteMatrix rt;                    /* rotation matrix              (cnt0-4)   */
    GteMatrix llm;                   /* light source matrix          (cnt8-12)  */
    GteMatrix lcm;                   /* light color matrix           (cnt16-20) */
    int32_t   tr[3];                 /* translation vector           (cnt5-7)   */
    int32_t   bk[3];                 /* background color             (cnt13-15) */
    int32_t   fc[3];                 /* far color                    (cnt21-23) */
    int32_t   ofx, ofy;              /* screen offset, 16.16         (cnt24-25) */
    int32_t   dqb;                   /* depth cueing offset          (cnt28)    */
    uint32_t  flag;                  /* FLAG, bit 31 kept up to date (cnt31)    */
    uint16_t  h;                     /* projection distance, unsigned (cnt26)   */
    int16_t   dqa;                   /* depth cueing coefficient     (cnt27)    */
    int16_t   zsf3, zsf4;            /* average Z scale factors      (cnt29-30) */

    /* Data registers (cop2r0-31) */
    int32_t   mac[4];                /* MAC0..MAC3                   (r24-27)   */
    uint32_t  res1;                  /* prohibited, plain storage    (r23)      */
    uint32_t  lzcs;                  /* leading bit count source     (r30)      */
    int16_t   v[3][3];               /* V0..V2 as (x, y, z)          (r0-5)     */
    int16_t   ir[4];                 /* IR0..IR3                     (r8-11)    */
    int16_t   sxy[3][2];             /* SXY0 (oldest)..SXY2, (x, y)  (r12-14)   */
    uint16_t  sz[4];                 /* SZ0 (oldest)..SZ3            (r16-19)   */
    uint16_t  otz;                   /* average Z                    (r7)       */
    uint8_t   rgbc[4];               /* R, G, B, CODE                (r6)       */
    uint8_t   rgb[3][4];             /* RGB0 (oldest)..RGB2          (r20-22)   */
} GteState;

extern GteState gte_state;

#if defined(__3DS__) && !defined(GTE_NO_INLINE)
static inline void gte_write_data_(int reg, uint32_t v) {
    if (__builtin_constant_p(reg) && reg >= 0 && reg < 6) {
        int16_t *p = gte_state.v[reg >> 1];
        if (reg & 1) p[2] = (int16_t)v;
        else { p[0] = (int16_t)v; p[1] = (int16_t)(v >> 16); }
    } else gte_write_data(reg, v);
}
static inline uint32_t gte_read_data_(int reg) {
    if (__builtin_constant_p(reg) && reg == 24) return (uint32_t)gte_state.mac[0];
    if (__builtin_constant_p(reg) && reg == 7) return gte_state.otz;
    return gte_read_data(reg);
}
static inline uint32_t gte_read_ctrl_(int reg) {
    if (__builtin_constant_p(reg) && reg == 31) return gte_state.flag;
    return gte_read_ctrl(reg);
}
#define gte_write_data(reg, v) gte_write_data_(reg, v)
#define gte_read_data(reg) gte_read_data_(reg)
#define gte_read_ctrl(reg) gte_read_ctrl_(reg)
#endif
