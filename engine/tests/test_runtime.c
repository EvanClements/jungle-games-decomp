#include "jungle/runtime.h"
#include "test_util.h"
#include <stdio.h>
#include <string.h>

/* --- byte-buffer assembler -------------------------------------------- */
typedef struct { uint8_t b[512]; size_t n; } buf_t;
static void put8(buf_t *b, uint8_t v)  { b->b[b->n++] = v; }
static void put16(buf_t *b, uint16_t v){ put8(b, v & 0xFF); put8(b, v >> 8); }
static uint16_t rd16_at(const uint8_t *p, size_t off) {
    return (uint16_t)(p[off] | ((uint16_t)p[off + 1] << 8));
}
static void patch16(buf_t *b, size_t at, uint16_t v) {
    b->b[at] = v & 0xFF; b->b[at + 1] = v >> 8;
}
static void tag(buf_t *b, uint16_t t)  { put16(b, t); }

/* Type-15 object handles are 16-bit words (uid + 0x7531) that the VM
   sign-extends to int32. Taking the word through a parameter keeps the
   call sites free of constant-truncation casts, which MSVC rejects under
   /W4 /WX (C4310). */
static int16_t h16(uint16_t word) { return (int16_t)word; }

/* The uid encoding builtin 90/91's constructors apply to a value; the record
   interpreter (FUN_1000_45b2) resolves it back, so a record word is the value
   wrapped by -0x7531 (the same wrap as +0x8ACF). */
static uint16_t ENCW(uint32_t v) { return (uint16_t)(v - 0x7531u); }

/* RPN expression helpers. Immediates are one word wide and may be negative,
   so take int32 and keep the low 16 bits. */
static void e_imm(buf_t *b, int32_t v)  { put8(b, 0x01); put16(b, (uint16_t)((uint32_t)v & 0xFFFFu)); }
static void e_var(buf_t *b, uint16_t u) { put8(b, 0x02); put16(b, u); }
static void e_addr(buf_t *b, uint16_t u){ put8(b, 0x04); put16(b, u); }
static void e_store(buf_t *b)           { put8(b, 0x08); }
static void e_call(buf_t *b, uint16_t argc) { put8(b, 0x0C); put16(b, 0); put16(b, argc); }
static void e_end(buf_t *b)             { put8(b, 0x00); }

/* STMT (0x4C): assign var uid = val. */
static size_t stmt_assign(buf_t *b, uint16_t uid, int16_t val) {
    size_t start = b->n;
    tag(b, 0x4C);
    put16(b, 0);                    /* size, patched below */
    e_addr(b, uid); e_imm(b, val); e_store(b); e_end(b);
    patch16(b, start + 2, (uint16_t)(b->n - start));
    return b->n - start;
}

/* EXPR (0x59): evaluate, keep result as the script return value. */
static size_t expr_ret(buf_t *b, int16_t val) {
    size_t start = b->n;
    tag(b, 0x59);
    put16(b, 0);                    /* size, patched below */
    e_imm(b, val); e_end(b);
    patch16(b, start + 2, (uint16_t)(b->n - start));
    return b->n - start;
}

static size_t jmp(buf_t *b, int16_t dist) {
    size_t start = b->n;
    tag(b, 0x25); put16(b, (uint16_t)dist);
    return b->n - start;
}
static size_t end(buf_t *b) { tag(b, 0x2C); return b->n; }

/* --- tests ------------------------------------------------------------- */

static int test_end(void) {
    buf_t b; memset(&b, 0, sizeof b);
    end(&b);
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_error e; int32_t rv = -1;
    CHECK(jg_script_exec(rt, b.b, b.n, &rv, &e) == JG_OK);
    CHECK(rv == 0);
    jg_runtime_destroy(rt);
    return 0;
}

static int test_stmt_and_return(void) {
    buf_t b; memset(&b, 0, sizeof b);
    stmt_assign(&b, 0x10, 5);
    expr_ret(&b, 42);
    end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_error e; int32_t rv = -1;
    CHECK(jg_script_exec(rt, b.b, b.n, &rv, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x10) == 5);
    CHECK(rv == 42);
    CHECK(jg_runtime_global_get(rt, 0x40AE) == 42);
    jg_runtime_destroy(rt);
    return 0;
}

/* Build the IF test script. Returns the false-arm offset. */
static size_t build_if_script(buf_t *b) {
    /* IF (0x4D) header at 0, size 10, expr = push.var(0x10); end. */
    size_t if_at = b->n;
    tag(b, 0x4D);
    put16(b, 0);                    /* skip (false arm), patched */
    put16(b, 10);                   /* size */
    e_var(b, 0x10); e_end(b);

    size_t true_at = b->n;          /* pos 10 */
    stmt_assign(b, 0x20, 99);
    jmp(b, 0);                      /* dist patched below */
    size_t false_at = b->n;         /* pos 22 + jmp size (4) = 26 */
    stmt_assign(b, 0x20, -1);
    size_t end_at = b->n;
    end(b);

    /* true-arm JMP at true_at+12 -> end_at */
    patch16(b, true_at + 12 + 2, (uint16_t)(end_at - (true_at + 12)));
    /* IF skip -> false_at */
    patch16(b, if_at + 2, (uint16_t)(false_at - if_at));
    return false_at;
}

static int test_if_true(void) {
    buf_t b; memset(&b, 0, sizeof b);
    build_if_script(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x10, 1);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x20) == 99);
    jg_runtime_destroy(rt);
    return 0;
}

static int test_if_false(void) {
    buf_t b; memset(&b, 0, sizeof b);
    build_if_script(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x10, 0);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x20) == -1);
    jg_runtime_destroy(rt);
    return 0;
}

static void build_switch_script(buf_t *b) {
    /* SWITCH (0x2B): uid 0x10, table at +10, 2 cases. */
    size_t sw = b->n;
    tag(b, 0x2B);
    put16(b, 0x10);                 /* uid */
    put16(b, 10);                   /* table offset */
    put16(b, 0);                    /* default dist, patched */
    put8(b, 2); put8(b, 0);         /* count + pad */

    /* match table: two {0x71, match, dist} entries */
    tag(b, 0x71); put16(b, 1); put16(b, 0);   /* dist patched */
    tag(b, 0x71); put16(b, 2); put16(b, 0);   /* dist patched */

    size_t case1 = b->n;
    stmt_assign(b, 0x30, 111);
    jmp(b, 0);                      /* patched to end */
    size_t case2 = b->n;
    stmt_assign(b, 0x30, 222);
    jmp(b, 0);                      /* patched to end */
    size_t dflt = b->n;
    stmt_assign(b, 0x30, -1);
    size_t end_at = b->n;
    end(b);

    /* patch distances */
    patch16(b, sw + 6, (uint16_t)(dflt - sw));          /* default */
    patch16(b, sw + 10 + 4, (uint16_t)(case1 - sw));    /* entry0 dist */
    patch16(b, sw + 10 + 4 + 6, (uint16_t)(case2 - sw));/* entry1 dist */
    patch16(b, case1 + 12 + 2, (uint16_t)(end_at - (case1 + 12)));
    patch16(b, case2 + 12 + 2, (uint16_t)(end_at - (case2 + 12)));
}

static int test_switch_match(void) {
    buf_t b; memset(&b, 0, sizeof b);
    build_switch_script(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x10, 2);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x30) == 222);
    jg_runtime_destroy(rt);
    return 0;
}

static int test_switch_default(void) {
    buf_t b; memset(&b, 0, sizeof b);
    build_switch_script(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x10, 9);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x30) == -1);
    jg_runtime_destroy(rt);
    return 0;
}

/* Tag 0x4E = link block. Header {0x4E, 0, u16 tbl, u16 size, u16 count} then
   a guard RPN expression, then executable case bodies; the match table is
   `count` 6-byte 0x71 entries at +tbl and may sit outside [0, size]. The
   default branch is +size (the byte after the code). JUNGBUGD res559 and
   JUNGHIPP res116 are the shipped shapes this reproduces. */
static void build_link_switch_script(buf_t *b, size_t *blk_out,
                                     size_t *table_out, int table_outside) {
    size_t blk = b->n;
    *blk_out = blk;
    tag(b, 0x4E);
    put16(b, 0);                    /* always 0 in shipped blocks */
    put16(b, 0);                    /* table offset, patched */
    put16(b, 0);                    /* code size, patched */
    put16(b, 2);                    /* case count */
    e_var(b, 0x10); e_end(b);       /* guard: selector = var 0x10 */

    size_t case1 = b->n;
    stmt_assign(b, 0x30, 111);
    size_t jmp1 = b->n;
    jmp(b, 0);                      /* patched to the block end */
    size_t case2 = b->n;
    stmt_assign(b, 0x30, 222);
    size_t jmp2 = b->n;
    jmp(b, 0);

    size_t size = b->n - blk;       /* code ends here (patched below) */
    size_t cont, table;
    if (table_outside) {
        /* JUNGHIPP res116 shape: the table follows the record, and the byte
           at +size is a one-record stub that jumps over it. */
        size_t stub = b->n;
        size_t j = b->n;
        jmp(b, 0);                  /* patched to `cont` */
        table = b->n;
        tag(b, 0x71); put16(b, 1); put16(b, (uint16_t)(case1 - blk));
        tag(b, 0x71); put16(b, 2); put16(b, (uint16_t)(case2 - blk));
        cont = b->n;
        patch16(b, j + 2, (uint16_t)(cont - j));
        (void)stub;
    } else {
        /* JUNGBUGD res559 shape: the table is the tail of the record. */
        table = b->n;
        tag(b, 0x71); put16(b, 1); put16(b, (uint16_t)(case1 - blk));
        tag(b, 0x71); put16(b, 2); put16(b, (uint16_t)(case2 - blk));
        size = b->n - blk;
        /* The default branch is +size, so the code there is the default path;
           the case bodies jump past it to the shared continuation. */
        stmt_assign(b, 0x30, -1);
        cont = b->n;
    }
    *table_out = table;
    patch16(b, blk + 4, (uint16_t)(table - blk));
    patch16(b, blk + 6, (uint16_t)size);
    patch16(b, jmp1 + 2, (uint16_t)(cont - jmp1));
    patch16(b, jmp2 + 2, (uint16_t)(cont - jmp2));
}

static int link_switch_case(int32_t sel, int32_t want, int table_outside) {
    buf_t b; memset(&b, 0, sizeof b);
    size_t blk, table;
    build_link_switch_script(&b, &blk, &table, table_outside);
    (void)blk; (void)table;
    end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x10, sel);
    jg_runtime_var_set(rt, 0x30, -123);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x30) == want);
    jg_runtime_destroy(rt);
    return 0;
}

static int test_link_switch_match(void) { return link_switch_case(1, 111, 0); }
static int test_link_switch_second(void) { return link_switch_case(2, 222, 0); }
static int test_link_switch_default(void) { return link_switch_case(9, -1, 0); }
/* Same switch with the match table outside the record (res116's shape). */
static int test_link_switch_outside(void) { return link_switch_case(1, 111, 1); }
static int test_link_switch_outside_default(void) {
    /* res116's default path is a bare stub: nothing is written. */
    return link_switch_case(7, -123, 1);
}

static int test_if_compare(void) {
    /* IF-compare (0x26): else_dist, uidA, uidB, op. 10 bytes. */
    buf_t b; memset(&b, 0, sizeof b);
    size_t ifc = b.n;
    tag(&b, 0x26);
    put16(&b, 0);                   /* else dist, patched */
    put16(&b, 0x10);                /* uidA = 3 */
    put16(&b, 0x11);                /* uidB = 5 */
    put8(&b, 4); put8(&b, 0);       /* op 4 = greater: valB > valA */
    size_t true_at = b.n;           /* pos 10 */
    stmt_assign(&b, 0x40, 1);
    jmp(&b, 0);
    size_t false_at = b.n;          /* pos 22+4=26 */
    stmt_assign(&b, 0x40, 0);
    size_t end_at = b.n;
    end(&b);

    patch16(&b, ifc + 2, (uint16_t)(false_at - ifc));
    patch16(&b, true_at + 12 + 2, (uint16_t)(end_at - (true_at + 12)));

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x10, 3);
    jg_runtime_var_set(rt, 0x11, 5);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_var_get(rt, 0x40) == 1);   /* 5 > 3 -> true */
    jg_runtime_destroy(rt);
    return 0;
}

/* Script-function calls (expr token 0x0D): locals frame + args + return. */
static int expr_eval(jg_runtime *rt, const uint8_t *buf, size_t n, int32_t *out);
typedef struct {
    jg_runtime *rt;
    int fn, argc, arg0, arg1;
    int local0, local1;   /* uid 0x13FE / 0x13FF as the callee sees them */
} call_log;
static void mock_script(void *ctx, uint16_t fn, const int32_t *args, uint16_t argc) {
    call_log *log = ctx;
    log->fn = fn;
    log->argc = argc;
    log->arg0 = argc > 0 ? args[0] : -999;
    log->arg1 = argc > 1 ? args[1] : -999;
    log->local0 = (int)jg_runtime_var_get(log->rt, 0x13FE);   /* frame slot 0 */
    log->local1 = (int)jg_runtime_var_get(log->rt, 0x13FF);   /* frame slot 1 */
    jg_runtime_global_set(log->rt, 0x40AE, 42);               /* callee return */
}

static int test_script_call(void) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 0x62);              /* fn handle */
    e_imm(&b, 777);               /* arg 0 */
    e_imm(&b, 888);               /* arg 1 */
    put8(&b, 0x0D);               /* call.extern */
    put16(&b, 4); put16(&b, 2);   /* frame_size=4, argc=2 */
    e_end(&b);

    call_log log;
    memset(&log, 0, sizeof log);

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = mock_script;
    ops.ctx = &log;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    log.rt = rt;

    int32_t out = 0;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == 42);
    CHECK(log.fn == 0x62 && log.argc == 2 && log.arg0 == 777 && log.arg1 == 888);
    /* Argument k is parked at local k of the callee's frame, i.e. uid 0x13FE+k
       (FUN_1008_1b5e: the last argument popped lands on the frame base). */
    CHECK(log.local0 == 777);
    CHECK(log.local1 == 888);
    CHECK(jg_runtime_var_get(rt, 0x13FE) == 0); /* frame popped afterwards */
    CHECK(jg_runtime_var_get(rt, 0x13FF) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* Nested call: the mock callee runs a second stream, which calls a
   grandchild with its own frame. Pins the fp arithmetic -- the callee's own
   slot 0 survives the inner call, the grandchild sees its own arguments, and
   the grandchild's window really is frame_size words below the caller's, so
   its slot k lands on the caller's slot (frame_size + k), as the original's
   overlapping windows do (findings/script_frames.md). Also covers
   frame=0,argc=1: the arguments are copied even when the callee reserves no
   locals (JUNGBURP res1130 -> res1131 depends on it). */
typedef struct {
    jg_runtime *rt;
    const uint8_t *inner;
    size_t inner_len;
    int calls;
    int failed;
    int outer_arg0, outer_scratch;   /* callee's uid 0x13FE / 0x1401 */
    int outer_after;                 /* callee's uid 0x13FE after the inner run */
    int outer_scratch_after;         /* callee's uid 0x1401 after the inner run */
    int grand_arg0, grand_arg1;
    int grand_slot2;                 /* grandchild's uid 0x1400 */
} nest_log;

/* Checks inside a call_script hook (which returns void). */
#define CHECK_LOG(l, cond) do { if (!(cond)) (l)->failed++; } while (0)

static void nest_script(void *ctx, uint16_t fn, const int32_t *args,
                        uint16_t argc) {
    nest_log *l = ctx;
    int32_t out = 0;
    (void)args;
    l->calls++;
    if (fn == 0x50) {                       /* callee */
        l->outer_arg0 = (int)jg_runtime_var_get(l->rt, 0x13FE);
        l->outer_scratch = (int)jg_runtime_var_get(l->rt, 0x1401);
        CHECK_LOG(l, expr_eval(l->rt, l->inner, l->inner_len, &out) == 0);
        l->outer_after = (int)jg_runtime_var_get(l->rt, 0x13FE);
        l->outer_scratch_after = (int)jg_runtime_var_get(l->rt, 0x1401);
        jg_runtime_global_set(l->rt, 0x40AE, 7);
        return;
    }
    /* grandchild (fn 0x51) */
    CHECK_LOG(l, argc == 2);
    l->grand_arg0 = (int)jg_runtime_var_get(l->rt, 0x13FE);
    l->grand_arg1 = (int)jg_runtime_var_get(l->rt, 0x13FF);
    l->grand_slot2 = (int)jg_runtime_var_get(l->rt, 0x1400);
    jg_runtime_global_set(l->rt, 0x40AE, 3);
}

static int test_script_call_nested(void) {
    /* grandchild call: fn 0x51, args 11 and 22, a 2-word frame. */
    buf_t inner; memset(&inner, 0, sizeof inner);
    e_imm(&inner, 0x51);
    e_imm(&inner, 11);
    e_imm(&inner, 22);
    put8(&inner, 0x0D);
    put16(&inner, 2); put16(&inner, 2);   /* frame_size=2, argc=2 */
    e_end(&inner);

    /* callee call: fn 0x50, one argument, no frame (frame_size=0). */
    buf_t outer; memset(&outer, 0, sizeof outer);
    e_imm(&outer, 0x50);
    e_imm(&outer, 555);
    put8(&outer, 0x0D);
    put16(&outer, 0); put16(&outer, 1);   /* frame_size=0, argc=1 */
    e_end(&outer);

    nest_log log;
    memset(&log, 0, sizeof log);
    log.inner = inner.b;
    log.inner_len = inner.n;

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = nest_script;
    ops.ctx = &log;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    log.rt = rt;

    int32_t rv = 0;
    CHECK(expr_eval(rt, outer.b, outer.n, &rv) == 0);
    CHECK(rv == 7);                     /* the callee's return register */
    CHECK(log.failed == 0);
    CHECK(log.calls == 2);
    CHECK(log.outer_arg0 == 555);       /* frame=0 still delivers the argument */
    CHECK(log.grand_arg0 == 11);        /* the grandchild sees its own args */
    CHECK(log.grand_arg1 == 22);
    CHECK(log.outer_after == 555);      /* the inner call did not clobber it */
    /* The grandchild's frame is 2 words BELOW the caller's base, and its
       window descends: slot 2 is 4 words below the caller's slot 0, i.e. the
       caller's slot 4 -- never written here, so 0. The overlap that does
       happen is on the far side (slot k <-> caller slot frame_size+k), which
       the shipped-shape test below pins. */
    CHECK(log.grand_slot2 == 0);
    /* Caller slot 3 (uid 0x1401) is exactly where the grandchild's slot 1
       (uid 0x13FF = argument 22) lands: 2 words below the caller's base. */
    CHECK(log.outer_scratch == 0);          /* before the inner call */
    CHECK(log.outer_scratch_after == 22);   /* the documented overlap */

    jg_runtime_destroy(rt);
    return 0;
}

/* The shipped shape that broke JUNGHIPP: `callscript(frame=1, argc=2)`, i.e.
   the callee gets MORE arguments than it declares local words. The original
   lowers the frame base by frame_size and parks argument k at uid 0x13FE+k,
   so the callee's slot 1 lands on the caller's slot 2 -- and crucially the
   caller's slot 0 is untouched. (Before 2026-12-04 the engine copied args
   ASCENDING from the new base, which put the callee's slot 1 on the caller's
   slot 0: JUNGHIPP res2432's loop counter was reset every iteration and the
   scene ran 200,000 script calls into the interpreter's step cap.) */
typedef struct {
    jg_runtime *rt;
    int arg0, arg1;          /* as the callee reads them */
    int callee_wrote;        /* what it left in its own slot 1 */
} overlap_log;

static void overlap_script(void *ctx, uint16_t fn, const int32_t *args,
                           uint16_t argc) {
    overlap_log *l = ctx;
    (void)fn; (void)args;
    if (argc != 2) return;
    l->arg0 = (int)jg_runtime_var_get(l->rt, 0x13FE);
    l->arg1 = (int)jg_runtime_var_get(l->rt, 0x13FF);
    /* A 1-word frame declaring 2 arguments: slot 1 is beyond the declared
       frame, exactly as shipped content uses it. */
    jg_runtime_var_set(l->rt, 0x13FF, 99);
    l->callee_wrote = (int)jg_runtime_var_get(l->rt, 0x13FF);
    jg_runtime_global_set(l->rt, 0x40AE, 0);
}

static int test_script_call_frame_overlap(void) {
    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    overlap_log log;
    memset(&log, 0, sizeof log);
    ops.call_script = overlap_script;
    ops.ctx = &log;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    log.rt = rt;

    CHECK(jg_runtime_frame_faults(rt) == 0);

    /* The caller's own slot 0 is the loop counter in the shipped stream. */
    jg_runtime_var_set(rt, 0x13FE, 5);
    CHECK(jg_runtime_var_get(rt, 0x13FE) == 5);

    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 0x52);                      /* callee */
    e_imm(&b, 1234);                      /* arg 0 -> uid 0x13FE */
    e_imm(&b, 7);                         /* arg 1 -> uid 0x13FF */
    put8(&b, 0x0D);
    put16(&b, 1); put16(&b, 2);           /* frame_size=1, argc=2 */
    e_end(&b);

    int32_t out = 0;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(log.arg0 == 1234);
    CHECK(log.arg1 == 7);
    CHECK(log.callee_wrote == 99);
    /* The caller's slot 0 survived the call -- this is the regression. */
    CHECK(jg_runtime_var_get(rt, 0x13FE) == 5);
    /* The frame is only 1 word wide, so the callee's slot k aliases the
       caller's slot (1 + k): slot 0 (arg 1234) sits on uid 0x13FF and slot 1
       (99) on uid 0x1400. Both are the original's behaviour (FUN_1008_1b5e
       parks args below the new base), and neither reaches slot 0. */
    CHECK(jg_runtime_var_get(rt, 0x13FF) == 1234);
    CHECK(jg_runtime_var_get(rt, 0x1400) == 99);
    CHECK(jg_runtime_frame_faults(rt) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 108 (S_072) toggles the HIDE flag (+0x5C), not the status byte
   (+0x4E) that builtin 68 reports: 108(uid, 1) hides, 108(uid, 0) shows.
   Builtin 109 is not show/hide either -- it is pause/resume (see
   test_pause_clock). */
static int test_showhide(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);

    /* The object table is keyed by handle (= resource index). Tag 0x02 would
       create this from a type-15 uid; the primitive is what it calls. */
    CHECK(jg_runtime_object_create(rt, 46, 46, 15) != NULL);
    CHECK(jg_runtime_objects(rt)[0].visible == true);
    CHECK(jg_runtime_objects(rt)[0].hidden == false);

    int32_t out = 0;
    buf_t q; memset(&q, 0, sizeof q);          /* 68(46) status */
    e_imm(&q, 68); e_imm(&q, 46); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0); CHECK(out == 1);

    memset(&q, 0, sizeof q);                   /* 108(0,1) hide all */
    e_imm(&q, 108); e_imm(&q, 0); e_imm(&q, 1); e_call(&q, 2); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_objects(rt)[0].hidden == true);
    CHECK(jg_runtime_objects(rt)[0].visible == true);   /* status untouched */

    memset(&q, 0, sizeof q);                   /* 68(46) still 1 */
    e_imm(&q, 68); e_imm(&q, 46); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0); CHECK(out == 1);

    memset(&q, 0, sizeof q);                   /* 108(0,0) show all */
    e_imm(&q, 108); e_imm(&q, 0); e_imm(&q, 0); e_call(&q, 2); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_objects(rt)[0].hidden == false);

    memset(&q, 0, sizeof q);                   /* 108(46,1) hide one */
    e_imm(&q, 108); e_imm(&q, 46); e_imm(&q, 1); e_call(&q, 2); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_objects(rt)[0].hidden == true);

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 109 pauses/resumes the clock and shifts deadlines on resume
   (JUNGLE.EXE 1008:e04a). What it pauses is exactly the two *script timer*
   tables: DS:0x5A5E is read only by FUN_1008_df36 (1008:df36) and
   FUN_1008_dfca (1008:dfca), and neither S_001's per-object loop nor
   FUN_1000_4b16 looks at it, so object animation keeps running while the
   tag-0x13 timers are held. JUNGBUGD proves it on the device: script 113
   calls 109(1) and the rules card's slide still runs
   (findings/bugdrop_intro_timeline.md section 9). */
static int test_pause_clock(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t q;

    /* timer 0 -> fn 5, 100 ms, one-shot */
    {
        buf_t b; memset(&b, 0, sizeof b);
        tag(&b, 0x13);
        put16(&b, 0);                  /* idx */
        put16(&b, 5);                  /* val = script fn */
        put16(&b, 100); put16(&b, 0);  /* delay = 100, literal */
        put8(&b, 0); put8(&b, 0);      /* mode literal, flags 0 (one-shot) */
        end(&b);
        jg_error e;
        CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    }
    CHECK(jg_runtime_timer_count(rt) == 1);

    jg_runtime_set_time(rt, 0);
    jg_runtime_set_time(rt, 50);

    /* 109(1) pauses at now=50 */
    memset(&q, 0, sizeof q);
    e_imm(&q, 109); e_imm(&q, 1); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_paused(rt) == true);

    /* 500 ms later nothing fires while paused */
    uint16_t fns[4];
    CHECK(jg_runtime_poll_timers(rt, 550, fns, 4) == 0);

    /* 109(0) resumes: the deadline shifts by the 500 ms pause */
    memset(&q, 0, sizeof q);
    e_imm(&q, 109); e_imm(&q, 0); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_paused(rt) == false);
    CHECK(jg_runtime_poll_timers(rt, 550, fns, 4) == 0);   /* was due at 100 */
    CHECK(jg_runtime_poll_timers(rt, 600, fns, 4) == 1);   /* 100 + 500 */
    CHECK(fns[0] == 5);

    jg_runtime_destroy(rt);
    return 0;
}


static int16_t res_type_cb(void *ctx, uint16_t uid);
static int16_t all_type15_cb(void *ctx, uint16_t uid);

/* Builtins 131/132 (S_078/S_079) read/write the object scratch word +0x3E.
   Both gate on a live type-15 object. */
static int test_object_attr(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = res_type_cb;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    int32_t out = -1;
    buf_t q; memset(&q, 0, sizeof q);          /* 101(0x8B9F): make type-15 obj */
    e_imm(&q, 101); e_imm(&q, h16(0x8B9F)); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_object_count(rt) == 1);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].res1_type == 15);

    /* 131(handle) -> 0 */
    memset(&q, 0, sizeof q);
    e_imm(&q, 131); e_imm(&q, h16(0x8B9F)); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(out == 0);

    memset(&q, 0, sizeof q);                   /* 132(handle, -7) */
    e_imm(&q, 132); e_imm(&q, h16(0x8B9F)); e_imm(&q, -7);
    e_call(&q, 2); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(o->attr3e == (uint16_t)-7);

    memset(&q, 0, sizeof q);                   /* 131 -> -7 (sign extended) */
    e_imm(&q, 131); e_imm(&q, h16(0x8B9F)); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(out == -7);

    /* Type gate: a non-type-15 handle leaves the value alone. */
    memset(&q, 0, sizeof q);
    e_imm(&q, 132); e_imm(&q, 999); e_imm(&q, 1234); e_call(&q, 2); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(o->attr3e == (uint16_t)-7);

    jg_runtime_destroy(rt);
    return 0;
}

/* Tag 0x05 {tag, obj_uid, behaviour_uid, flags}: create the type-15 object and
   record the type-13 behaviour resource. The handle is the resource index
   (literal uid = handle + 0x8ACF). */
static int test_create_and_bind(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05);
    put16(&b, 0x8B16);            /* obj uid  -> handle 0x47 */
    put16(&b, 0x8B17);            /* behaviour uid -> 0x48 */
    put16(&b, 0);                 /* flags */
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    CHECK(jg_runtime_object_count(rt) == 1);
    const jg_object *o = jg_runtime_objects(rt);
    CHECK(o[0].handle == 0x47);
    CHECK(o[0].uid == 0x8B16);
    CHECK(o[0].res1 == 0x47 && o[0].res1_type == 15);
    CHECK(o[0].behaviour_res == 0x48);
    CHECK(o[0].alive == true);
    jg_runtime_destroy(rt);
    return 0;
}

/* --- type-13 behaviour blocks (S_039 / 45b2 / 4b16) ------------------- */

typedef struct {
    const uint8_t *data;
    size_t len;
    uint16_t word;              /* script word that names the payload */
} payload_ctx;

static bool payload_cb(void *ctx, uint16_t word, const uint8_t **data,
                       size_t *len) {
    payload_ctx *p = ctx;
    if (word != p->word) return false;
    *data = p->data;
    *len = p->len;
    return true;
}

/* kind 11 (arm-once delay) followed by kind 12 (immediate move): the bind runs
   the delay record, the move only lands when the engine clock reaches it. */
static int test_behaviour_delay_then_move(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 11); put16(&blk, 0x20); put16(&blk, 0);        /* delay var[0x20] */
    tag(&blk, 12); put16(&blk, 0x21); put16(&blk, 0x22); put16(&blk, 0);

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x20, 30);
    jg_runtime_var_set(rt, 0x21, 100);
    jg_runtime_var_set(rt, 0x22, 200);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    CHECK(jg_runtime_object_count(rt) == 1);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_data != NULL);
    CHECK(o[0].beh_size == blk.n);
    CHECK(o[0].beh_kind == 11);              /* bind applied the delay record */
    CHECK(o[0].x == 0 && o[0].y == 0);
    CHECK(jg_runtime_behaviour_bound(rt) == 1);

    CHECK(jg_runtime_behaviour_tick(rt, 0) == 0);   /* arms the delay */
    CHECK(o[0].beh_kind == 11 && o[0].x == 0);
    CHECK(jg_runtime_behaviour_tick(rt, 29) == 0);  /* not due yet */
    CHECK(o[0].x == 0);
    CHECK(jg_runtime_behaviour_tick(rt, 30) == 1);  /* fires and moves */
    CHECK(o[0].x == 100 && o[0].y == 200);
    CHECK(o[0].beh_data == NULL);            /* block consumed -> S_010 unbind */
    CHECK(jg_runtime_behaviour_bound(rt) == 0);
    CHECK(jg_runtime_behaviour_inert(rt) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* Type-13 kind 0x14 (20) is a wrapper: its second word is the record's byte
   length and the bytes after it are a *command stream*, run through the
   record executor by FUN_1000_43be -> FUN_1008_c59e type 0x14 ->
   FUN_1008_c724. The enter path (FUN_1000_45b2) has no case for it, so the
   payload runs on the next animate tick, and FUN_1000_4164 then advances by
   the wrapper's size.

   Shipped shape: res588 = `14 00 0a 00 01 00 db 8a 00 00` (call script uid
   0x8ADB = handle 12) followed by a second wrapper. */
static uint16_t g_calls[8];
static size_t g_call_n;
static void record_script_calls(void *ctx, uint16_t fn, const int32_t *args,
                                uint16_t argc) {
    (void)ctx; (void)args; (void)argc;
    if (g_call_n < 8) g_calls[g_call_n++] = fn;
}

/* The per-object behaviour tick is NOT part of the pause: an object with a
   behaviour record whose deadline is due advances while 109(1) is in effect.
   Builtin 109 sets DS:0x5A5E, whose only readers are the two script-timer
   tables (FUN_1008_df36/FUN_1008_dfca); S_001's loop gates on +0x34/+0x5B/
   +0x5C instead. */
static int test_pause_does_not_stop_objects(void) {
    /* The observation: a kind-21 callback object (the shape JUNGBUGD res113
       leaves behind for the card page -- 91(109,21,96,0)) fires its script on
       a tick while 109(1) is in effect. Pausing must not swallow it. */
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.call_script = record_script_calls;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    g_call_n = 0;
    jg_object *o = jg_runtime_object_create(rt, 0x6d, 0x6d, 15);
    CHECK(o != NULL);
    int32_t out = 0;
    buf_t q; memset(&q, 0, sizeof q);                 /* 91(109, 21, 96, 0) */
    e_imm(&q, 91); e_imm(&q, 0x6d); e_imm(&q, 21); e_imm(&q, 96); e_imm(&q, 0);
    e_call(&q, 4); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    /* The record is appended to the object's behaviour array and is current;
       the callback body lives in beh_tick case 21 (43be/c4a6), not in a
       single-record field. */
    CHECK(o->behavior == 0);
    CHECK(o->beh_data != NULL && o->beh_kind == 21 && o->beh_cursor == 1);

    memset(&q, 0, sizeof q);                          /* 109(1): pause */
    e_imm(&q, 109); e_imm(&q, 1); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(jg_runtime_paused(rt) == true);

    jg_runtime_behaviour_tick(rt, 1000);
    CHECK(g_call_n == 1 && g_calls[0] == 96);         /* the callback ran */
    CHECK(jg_runtime_paused(rt) == true);             /* still paused */

    jg_runtime_destroy(rt);
    return 0;
}

static int test_type13_wrapper(void) {
    /* wrapper 1: payload = tag 0x01 {uid 0x8AD6 (= handle 7), frame 0, argc 0} */
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 20); put16(&blk, 10);
    tag(&blk, 0x01); put16(&blk, 0x8AD6); put8(&blk, 0); put8(&blk, 0);
    /* wrapper 2: payload = tag 0x05 bind behaviour uid 0x8B17 to object uid
       0x8B16 -- the second shipped wrapper's shape, but with a move record
       after it so the chain can be observed. */
    tag(&blk, 20); put16(&blk, 10);
    tag(&blk, 0x01); put16(&blk, 0x8AD7); put8(&blk, 0); put8(&blk, 0);
    tag(&blk, 12); put16(&blk, 0x21); put16(&blk, 0x22); put16(&blk, 0);

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.call_script = record_script_calls;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x21, 100);
    jg_runtime_var_set(rt, 0x22, 200);
    g_call_n = 0;

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_object_count(rt) == 1);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_data != NULL);
    CHECK(o[0].beh_kind == 20);              /* the wrapper is current */
    CHECK(g_call_n == 0);                    /* not run at bind time */

    CHECK(jg_runtime_behaviour_tick(rt, 16) == 0);
    CHECK(g_call_n == 1 && g_calls[0] == 7); /* first payload: handle 7 */
    CHECK(o[0].beh_kind == 20);              /* now the second wrapper */
    CHECK(o[0].beh_cursor == 11);              /* record 2 at +10 */

    CHECK(jg_runtime_behaviour_tick(rt, 32) == 1);
    CHECK(g_call_n == 2 && g_calls[1] == 8); /* second payload: handle 8 */
    CHECK(o[0].x == 100 && o[0].y == 200);   /* chained onto the move */

    /* The wrapper's lengths are honoured by the walker: the move record ends
       exactly at blk.n, so the block is consumed and S_010 unbinds. */
    CHECK(o[0].beh_data == NULL);
    CHECK(jg_runtime_behaviour_bound(rt) == 0);
    CHECK(jg_runtime_behaviour_inert(rt) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* CreateDispatch(15, uid) on an existing object is a no-op in the original
   (FUN_1008_669c -> 5e9a returns the instantiated object). It must not
   re-point the object's type-15 bank: tag 0x18 re-binds object 0x8D12 to
   res1004, and the following tag 0x05 on the same object used to undo it. */
static int test_create_keeps_bank(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    jg_object *o = jg_runtime_object_create(rt, 0x243, 0x243, 15);
    CHECK(o != NULL && o->res1 == 0x243);
    o->res1 = 1004;                          /* the tag-0x18 re-bind */
    jg_object *again = jg_runtime_object_create(rt, 0x243, 0x243, 15);
    CHECK(again == o);
    CHECK(again->res1 == 1004);              /* bank survives */
    CHECK(jg_runtime_object_count(rt) == 1);

    jg_runtime_destroy(rt);
    return 0;
}

/* Kind 6 with count 0 is an unbounded loop: FUN_1000_4164 reads
   {kind, count, reload, back} at +2/+4/+6, and when count is 0 it neither
   decrements nor falls through -- it jumps to `back` (0 = the block start)
   and the enter pass re-applies the first record. That is the shipped menu's
   hover animation: JUNGMAIN res105 is exactly
   `01 00 <first> <last> 00 00 <interval> | 06 00 00 00 00 00 00 00`, so the
   sign alternates blue/orange every 2 x interval (measured against the
   original: 0.33 s orange, 0.33 s blue, ~0.66 s period). */
static int test_behaviour_kind6_loop(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 1);
    put16(&blk, (uint16_t)(0x8ACF + 0));      /* first  */
    put16(&blk, (uint16_t)(0x8ACF + 1));      /* last   */
    put16(&blk, 0);                           /* count (written by 6364) */
    put16(&blk, (uint16_t)(0x8ACF + 333));    /* interval 333 ms      */
    tag(&blk, 6);                             /* loop {0, 0, back 0}  */
    put16(&blk, 0); put16(&blk, 0); put16(&blk, 0);

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    jg_object *o = jg_runtime_object_create(rt, 0x8B16, 0x8B16, 15);
    CHECK(o != NULL);
    jg_runtime_behaviour_bind(rt, o, blk.b, blk.n);
    CHECK(o->beh_kind == 1);
    CHECK(o->frame == 0);                     /* enter: frame = first */
    CHECK(rd16_at(o->beh_data, 6) == 2);      /* count = |1-0|+1 */

    CHECK(jg_runtime_behaviour_tick(rt, 0) == 0);   /* due at once: two left */
    CHECK(o->frame == 1);
    CHECK(rd16_at(o->beh_data, 6) == 1);
    /* 63ee steps in the window's direction and wraps to `first` past the far
       end, so the second fire is blue again, not a third frame. */
    CHECK(jg_runtime_behaviour_tick(rt, 333) == 0); /* count 0, interval != 0 */
    CHECK(o->frame == 0);
    CHECK(rd16_at(o->beh_data, 6) == 0);
    /* count 0 -> finished -> advance -> kind 6 loops back to 0 -> the window
       is re-entered and the frame restarts on `first`. One cycle is 2 x the
       interval: 0.33 s orange, 0.33 s blue. */
    CHECK(jg_runtime_behaviour_tick(rt, 666) == 0);   /* no anchor moves */
    CHECK(o->beh_data != NULL);               /* never unbound */
    CHECK(o->beh_kind == 1);
    CHECK(o->frame == 0);
    CHECK(rd16_at(o->beh_data, 6) == 2);
    CHECK(jg_runtime_behaviour_bound(rt) == 1);

    /* ... and the cycle keeps running. */
    CHECK(jg_runtime_behaviour_tick(rt, 999) == 0);
    CHECK(o->frame == 1);

    jg_runtime_destroy(rt);
    return 0;
}

/* FUN_1000_6364's contract: the shared frame-window setter behind kind 1 and
   kind 15 (decoded 2026-12-07). Three properties the pre-decode port did not
   have:

   1. kind 15's record is {15, current, first, last} -- the window lives at +4
      and +6, not +2 and +4, and the frame is the *clamped* current at +2.
   2. The current-frame argument is clamped into the window (`first` when it
      falls outside).
   3. A window whose endpoints are not valid frames of the object's sprite
      bank (obj+0x40) is rejected: nothing is written, and kind 1 still writes
      the returned count 0 to record +6. */
static uint16_t g_frame_total;
static int32_t frame_count_cb(void *ctx, uint16_t handle) {
    (void)ctx; (void)handle;
    return (int32_t)g_frame_total;
}

static int test_frame_window_contract(void) {
    /* --- kind 15: {15, current 4, first 2, last 7} on an 8-frame bank --- */
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 15);
    put16(&blk, (uint16_t)(0x8ACF + 4));      /* current */
    put16(&blk, (uint16_t)(0x8ACF + 2));      /* first */
    put16(&blk, (uint16_t)(0x8ACF + 7));      /* last */
    tag(&blk, 8);                             /* kind 8 stops the chain */

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.frame_count = frame_count_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    g_frame_total = 8;

    jg_object *o = jg_runtime_object_create(rt, 0x8B16, 0x8B16, 15);
    CHECK(o != NULL);
    o->frame = 0;
    jg_runtime_behaviour_bind(rt, o, blk.b, blk.n);
    CHECK(o->beh_frame_first == 2);
    CHECK(o->beh_frame_last == 7);
    CHECK(o->beh_frame_ascending == true);
    CHECK(o->beh_animated == true);
    CHECK(o->frame == 4);                     /* current, inside the window */
    CHECK(o->beh_kind == 8);                  /* kind 15 chained into 8 */

    /* current outside the window clamps to `first` */
    buf_t b9; memset(&b9, 0, sizeof b9);
    tag(&b9, 15); put16(&b9, (uint16_t)(0x8ACF + 9));
    put16(&b9, (uint16_t)(0x8ACF + 2)); put16(&b9, (uint16_t)(0x8ACF + 7));
    tag(&b9, 8);
    jg_runtime_behaviour_bind(rt, o, b9.b, b9.n);
    CHECK(o->frame == 2);

    /* --- the obj+0x40 guard, in one chain: on a 3-frame bank [0,2] is
       accepted and [0,5] right behind it is rejected, leaving the first
       window and its frame exactly as they were --- */
    g_frame_total = 3;
    o->frame = 0;
    buf_t bad; memset(&bad, 0, sizeof bad);
    tag(&bad, 15); put16(&bad, (uint16_t)(0x8ACF + 1));
    put16(&bad, (uint16_t)(0x8ACF + 0)); put16(&bad, (uint16_t)(0x8ACF + 2));
    tag(&bad, 15); put16(&bad, (uint16_t)(0x8ACF + 1));
    put16(&bad, (uint16_t)(0x8ACF + 0)); put16(&bad, (uint16_t)(0x8ACF + 5));
    tag(&bad, 8);
    jg_runtime_behaviour_bind(rt, o, bad.b, bad.n);
    CHECK(o->frame == 1);                     /* from the accepted window */
    CHECK(o->beh_frame_first == 0 && o->beh_frame_last == 2);
    CHECK(o->beh_kind == 8);                  /* still chained */

    /* --- kind 1: the count is written even when rejected --- */
    buf_t k1; memset(&k1, 0, sizeof k1);
    tag(&k1, 1); put16(&k1, (uint16_t)(0x8ACF + 1));
    put16(&k1, (uint16_t)(0x8ACF + 5)); put16(&k1, 0);
    put16(&k1, (uint16_t)(0x8ACF + 0));       /* interval 0 */
    jg_runtime_behaviour_bind(rt, o, k1.b, k1.n);
    CHECK(o->frame == 1);                     /* frame unchanged */
    CHECK(rd16_at(o->beh_data, 6) == 0);      /* rejected -> count 0 */

    /* accepted: window 1..5 on 8 frames -> frame 1, count 5 */
    g_frame_total = 8;
    o->frame = 4;
    jg_runtime_behaviour_bind(rt, o, k1.b, k1.n);
    CHECK(o->frame == 1);                     /* resets to first */
    CHECK(o->beh_frame_first == 1 && o->beh_frame_last == 5);
    CHECK(rd16_at(o->beh_data, 6) == 5);

    jg_runtime_destroy(rt);
    return 0;
}

/* Type-13 kind 1 window semantics (FUN_1000_6364 + FUN_1000_35cc +
   FUN_1000_63ee): first/last land in obj+0x48/0x4A, the direction in
   obj+0x53 (first <= last), the frame resets to `first` on entry (the current
   argument 6364 receives *is* `first`), and the count is |last-first|+1. Each
   due tick steps the frame one position in the window's direction and wraps
   to `first` past the far end. 35cc tests the count before the deadline and a
   zero count returns "advance", which is how a finished window reaches the
   record behind it -- shipped behaviours put a tag-0x14 wrapper there that
   calls 556(next step). */
static int test_frame_window_step(void) {
    /* kind 1 {1, first, last, 0, interval}; frames are uid-form indices. */
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 1); put16(&blk, 0x8AD2); put16(&blk, 0x8AD4); /* 3 .. 5 */
    put16(&blk, 0); put16(&blk, 0x8ACF);                    /* interval = 0 */
    tag(&blk, 12); put16(&blk, 0x8AD6); put16(&blk, 0x8AD8); put16(&blk, 0);
    /* kind 12: absolute move to frame-index-form 7, 9 */

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_frame_first == 3 && o[0].beh_frame_last == 5);
    CHECK(o[0].beh_frame_ascending == true);
    CHECK(o[0].frame == 3);

    /* Interval 0: every tick is due, so each tick steps one frame. */
    CHECK(jg_runtime_behaviour_tick(rt, 0) == 0);   /* count 3 -> 2 */
    CHECK(o[0].frame == 4);
    CHECK(jg_runtime_behaviour_tick(rt, 16) == 0);  /* count 2 -> 1 */
    CHECK(o[0].frame == 5);
    CHECK(jg_runtime_behaviour_tick(rt, 32) == 1);  /* count 1 -> 0: advance */
    CHECK(o[0].frame == 3);                         /* wrapped to first */
    CHECK(o[0].x == 7 && o[0].y == 9);              /* chained kind-12 move */
    CHECK(o[0].beh_data == NULL);                   /* block consumed */

    /* Descending window: 5 .. 3 records the descending direction. */
    buf_t blk2; memset(&blk2, 0, sizeof blk2);
    tag(&blk2, 1); put16(&blk2, 0x8AD4); put16(&blk2, 0x8AD2);
    put16(&blk2, 0); put16(&blk2, 0x8ACF);
    payload_ctx pc2 = { blk2.b, blk2.n, 0x8B19 };
    jg_runtime_ops ops2; memset(&ops2, 0, sizeof ops2);
    ops2.res_type = all_type15_cb;
    ops2.res_data = payload_cb;
    ops2.ctx = &pc2;
    jg_runtime *rt2 = jg_runtime_create(&ops2);
    CHECK(rt2 != NULL);
    buf_t b2; memset(&b2, 0, sizeof b2);
    tag(&b2, 0x05); put16(&b2, 0x8B18); put16(&b2, 0x8B19); put16(&b2, 0);
    end(&b2);
    CHECK(jg_script_exec(rt2, b2.b, b2.n, NULL, &e) == JG_OK);
    jg_object *o2 = jg_runtime_objects_mut(rt2);
    CHECK(o2[0].beh_frame_ascending == false);
    CHECK(o2[0].frame == 5);
    /* A current frame inside the window is kept (3 is inside 5..3). */
    /* The current-frame argument 6364 receives is the window's *first*
       endpoint (1000:4616 resolves +2 twice), so entering a window restarts
       the animation on `first`: an object already sitting inside the window
       is reset too, not kept. */
    jg_object *o3 = jg_runtime_object_create(rt2, 0x8B1A, 0x8B1A, 15);
    CHECK(o3 != NULL);
    o3->frame = 3;
    jg_runtime_behaviour_bind(rt2, o3, blk2.b, blk2.n);
    CHECK(o3->frame == 5);
    o3->frame = 9;
    jg_runtime_behaviour_bind(rt2, o3, blk2.b, blk2.n);
    CHECK(o3->frame == 5);
    /* Descending: 5 -> 4 -> 3 -> wrap to 5. */
    CHECK(jg_runtime_behaviour_tick(rt2, 0) == 0);
    CHECK(o2[0].frame == 4);
    CHECK(jg_runtime_behaviour_tick(rt2, 16) == 0);
    CHECK(o2[0].frame == 3);
    CHECK(jg_runtime_behaviour_tick(rt2, 32) == 0);  /* advance, nothing moves */
    CHECK(o2[0].frame == 5);
    CHECK(o2[0].beh_data == NULL);                   /* block consumed */

    jg_runtime_destroy(rt);
    jg_runtime_destroy(rt2);
    return 0;
}

/* Tag 0x22 (FUN_1008_9f30): run one record of a **type-9** script table.
   n = var[counter]; run the n-th table record when n < count, else the `alt`
   script; then increment the counter. JUNGMAIN's menu idle sequence rides on
   this: res60 runs res61 (seven tag-0x01 steps) by v0011, and res544 runs
   res545 by v0027. */
static const uint8_t g_table[] = {
    /* two tag-0x01 calls: uid 0x8AD6 (= handle 7) and 0x8AD7 (= handle 8) */
    0x01, 0x00, 0xd6, 0x8a, 0x00, 0x00,
    0x01, 0x00, 0xd7, 0x8a, 0x00, 0x00
};
static int16_t table_res_type(void *ctx, uint16_t uid) {
    (void)ctx;
    /* uid 0x8AD4 resolves to handle 5: the type-9 table. */
    return jg_runtime_var_get((const jg_runtime *)ctx, uid) == 5 ? 9 : 15;
}
static bool table_payload(void *ctx, uint16_t handle, const uint8_t **data,
                          size_t *len) {
    (void)ctx;
    if (handle != 5) return false;
    *data = g_table;
    *len = sizeof g_table;
    return true;
}

static int test_table22_step(void) {
    g_call_n = 0;
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = table_res_type;
    ops.res_payload = table_payload;
    ops.call_script = record_script_calls;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    /* {0x22, table uid 0x8AD4 (handle 5), alt uid 0x8AD6 (handle 7),
       counter v0020, run_alt = 0, inc = 1} */
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x22); put16(&b, 0x8AD4); put16(&b, 0x8AD6);
    put16(&b, 0x0020); put8(&b, 0); put8(&b, 1);
    end(&b);
    jg_error e;

    CHECK(jg_runtime_var_get(rt, 0x20) == 0);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 1 && g_calls[0] == 7);      /* table record 0 */
    CHECK(jg_runtime_var_get(rt, 0x20) == 1);

    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 2 && g_calls[1] == 8);      /* table record 1 */
    CHECK(jg_runtime_var_get(rt, 0x20) == 2);

    /* n == count: with run_alt = 0 nothing runs, but the counter still moves;
       that is how the sequence terminates. */
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 2);
    CHECK(jg_runtime_var_get(rt, 0x20) == 3);

    /* run_alt = 1 in the same state runs the alt script instead. */
    patch16(&b, 6, 0x0021);                      /* a fresh counter */
    b.b[8] = 1;                                  /* run_alt */
    jg_runtime_var_set(rt, 0x21, 2);             /* past the end */
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 3 && g_calls[2] == 7);
    CHECK(jg_runtime_var_get(rt, 0x21) == 3);

    jg_runtime_destroy(rt);
    return 0;
}

/* Tag 0x20 (c724 case 0x20): {tag, uid, script}. The script runs only when
   the resource the uid names is ready -- for type 15 that means its sprite
   object exists (FUN_1008_6782's descriptor +4 gate). Default off; enabled
   through jg_runtime_enable_tag20. */
static int test_tag20_gate(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.call_script = record_script_calls;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    CHECK(jg_runtime_tag20_enabled(rt) == false);
    g_call_n = 0;

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x20); put16(&b, 0x8EBB); put16(&b, 0x8EB9);   /* res1004 -> 1002 */
    end(&b);
    jg_error e;
    /* Disabled: the record is a side effect and runs nothing. */
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 0);

    jg_runtime_enable_tag20(rt, true);
    CHECK(jg_runtime_tag20_enabled(rt) == true);
    /* Enabled but the target object does not exist -> gate fails. */
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 0);

    /* Create the type-15 object the uid names: resolve(0x8EBB) = 1004. */
    CHECK(jg_runtime_object_create(rt, 1004, 1004, 15) != NULL);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(g_call_n == 1 && g_calls[0] == 1002);

    jg_runtime_destroy(rt);
    return 0;
}

/* Type-13 kind 2 = dynamic composite: the record names up to 4 frames of the
   object's own type-15 frame bank, 0xFFFF entries are skipped, the part set is
   replaced when it changes, and the record advances once evaluated (return 1
   when the interval is zero, else it stays until the next due tick). */
/* Frame-bank map for the kind-2 test (single-threaded test binary). */
static uint16_t g_frame[8], g_sprite[8];
static int g_frame_n;
static bool frame_cb(void *ctx, uint16_t handle, uint16_t frame,
                     uint16_t *out) {
    (void)ctx; (void)handle;
    for (int i = 0; i < g_frame_n; i++)
        if (g_frame[i] == frame) { *out = g_sprite[i]; return true; }
    return false;
}

static int test_behaviour_kind2_parts(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 2);
    put16(&blk, 0x8ACF);              /* frame 0 */
    put16(&blk, 0x8AD0);              /* frame 1 */
    put16(&blk, 0xFFFF);              /* skipped */
    put16(&blk, 0x8AD2);              /* frame 3 */
    put16(&blk, 0xFFFF);              /* keep the current interval */
    put8(&blk, 0);                    /* evaluated flag */
    put8(&blk, 4);                    /* index count */

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    g_frame_n = 3;
    g_frame[0] = 0; g_sprite[0] = 101;
    g_frame[1] = 1; g_sprite[1] = 102;
    g_frame[2] = 3; g_sprite[2] = 103;
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.frame_sprite = frame_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_kind == 2);
    CHECK(o[0].part_count == 0);

    /* interval 0 -> evaluate and advance in the same tick (the tick returns
       how many anchors moved, which for a composite is 0) */
    CHECK(jg_runtime_behaviour_tick(rt, 0) == 0);
    CHECK(o[0].part_count == 3);
    CHECK(o[0].part_sprite[0] == 101);
    CHECK(o[0].part_sprite[1] == 102);
    CHECK(o[0].part_sprite[2] == 103);
    CHECK(o[0].beh_data == NULL);          /* record consumed */

    jg_runtime_destroy(rt);
    return 0;
}

/* kind 9 with a large step count: the interpolation must be computed in 64
   bits. A kind 12 moves the object to -32768 first, so the delta to +32767 is
   65535 and delta*t (t up to the 60000 steps) reaches 3.9e9 -- over int32. */
static int test_behaviour_large_steps(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 12);                    /* immediate absolute move */
    put16(&blk, 0x23); put16(&blk, 0x24);
    put8(&blk, 0); put8(&blk, 0);
    tag(&blk, 9);
    put16(&blk, 0x20);            /* R+2  steps = var[0x20] */
    put8(&blk, 0);                /* R+4  step divisor flag */
    put8(&blk, 0);                /* R+5  relative */
    put16(&blk, 0x21);            /* R+6  target x = var[0x21] */
    put16(&blk, 0x22);            /* R+8  target y = var[0x22] */
    for (int i = 0; i < 6; i++) put16(&blk, 0);   /* R+0xA..R+0x14 runtime */

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x20, 60000);
    jg_runtime_var_set(rt, 0x21, 32767);
    jg_runtime_var_set(rt, 0x22, 0);
    jg_runtime_var_set(rt, 0x23, -32768);
    jg_runtime_var_set(rt, 0x24, 0);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_kind == 9);
    CHECK(o[0].x == -32768);

    uint32_t now = 0;
    for (int i = 0; i < 60100 && o[0].beh_data; i++) {
        (void)jg_runtime_behaviour_tick(rt, now);
        now += 1;
    }
    CHECK(o[0].x == 32767 && o[0].y == 0);   /* exact landing, no overflow */
    jg_runtime_destroy(rt);
    return 0;
}

/* Kind 14 is S_036, i.e. TIMER A; a kind-9 body (3f34) reads TIMER B
   (+0x14/+0x1C). A kind-14 record therefore does NOT gate a following kind 9:
   the step runs on every frame until timer B is armed. (The port used to run
   kind 9 on timer A, which made this pair look like one clock; kind 16 is the
   record that arms timer B -- see test_behaviour_timed_curve.) */
static int test_behaviour_interval_kind14(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 14); put16(&blk, 0x20);            /* 4-byte record: {kind, ms} */
    tag(&blk, 9);
    put16(&blk, 0x21);            /* steps */
    put8(&blk, 0); put8(&blk, 0);
    put16(&blk, 0x22);            /* target x */
    put16(&blk, 0x23);            /* target y */
    for (int i = 0; i < 6; i++) put16(&blk, 0);

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x20, 25);   /* interval */
    jg_runtime_var_set(rt, 0x21, 10);   /* steps */
    jg_runtime_var_set(rt, 0x22, 100);
    jg_runtime_var_set(rt, 0x23, 0);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_kind == 9);
    CHECK(o[0].interval_a == 25);                    /* kind 14 -> timer A */
    CHECK(o[0].due_b == 0);                          /* timer B unarmed */

    CHECK(jg_runtime_behaviour_tick(rt, 24) == 1);   /* steps without timer B */
    CHECK(o[0].x == 10);                             /* 100 * 1/10 */
    CHECK(jg_runtime_behaviour_tick(rt, 25) == 1);
    CHECK(o[0].x == 20);                             /* second step */
    CHECK(jg_runtime_behaviour_tick(rt, 26) == 1);
    CHECK(o[0].x == 30);

    jg_runtime_destroy(rt);
    return 0;
}

/* The kinds-7/12 tail: a kind 7 that does NOT move, followed by an interval
   and a timed mover, must step immediately (the original clears the deadline
   and ticks the current record once after the 7/12 recursion returns). */
static int test_behaviour_kind7_tail(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 7);                 /* mirror only: no dx/dy -> no move */
    put16(&blk, 0); put16(&blk, 0); put16(&blk, 0); put16(&blk, 0);
    tag(&blk, 16); put16(&blk, 0x20); put16(&blk, 0);   /* interval 25 ms */
    tag(&blk, 9);
    put16(&blk, 0x21); put8(&blk, 0); put8(&blk, 0);
    put16(&blk, 0x22); put16(&blk, 0x23);
    for (int i = 0; i < 6; i++) put16(&blk, 0);

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x20, 25);
    jg_runtime_var_set(rt, 0x21, 10);
    jg_runtime_var_set(rt, 0x22, 100);
    jg_runtime_var_set(rt, 0x23, 0);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_kind == 9);

    /* 45b2's kind-7/12 tail clears TIMER A (+0x18/+0x1A) and ticks the
       current record once, but a kind-9 body (3f34) runs on TIMER B: the tail
       therefore does not make it step early. Nothing moves until timer B's
       deadline, which the kind-16 record armed at +25 ms. */
    CHECK(o[0].x == 0);
    CHECK(jg_runtime_behaviour_tick(rt, 24) == 0);
    CHECK(jg_runtime_behaviour_tick(rt, 25) == 1);
    CHECK(o[0].x == 10);
    jg_runtime_destroy(rt);
    return 0;
}

/* Kind 22 = "bind a preloaded sprite" (FUN_1000_4d86). The record is 12 bytes
   {22, uid, 0, sprite_off, sprite_seg, gate}; the body returns 0 (no advance)
   in every path, so the walker stays on it. Shipped content has exactly one
   such record -- JUNGLE.BIN res87, gated off by byte +0x0A = 0 and a null
   pointer -- so the faithful behaviour on this corpus is a no-op that does not
   advance, and only a record with a real sprite pointer is counted inert. */
static int test_behaviour_kind22(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    /* The shipped shape, verbatim: `16 00 03 8b 00 00 00 00 00 00 00 00`. */
    tag(&blk, 22);
    put16(&blk, 0x8B03);          /* uid */
    put16(&blk, 0);               /* unused */
    put16(&blk, 0);               /* sprite far pointer: offset */
    put16(&blk, 0);               /*                        segment */
    put16(&blk, 0);               /* gate byte +0x0A, pad +0x0B */

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_kind == 22);

    /* Gated: ten ticks change nothing, do not advance and count nothing. */
    for (uint32_t t = 0; t < 10; t++) jg_runtime_behaviour_tick(rt, 16 * (t + 1));
    CHECK(o[0].beh_kind == 22);
    CHECK(jg_runtime_behaviour_inert(rt) == 0);

    /* A record that does carry a sprite pointer is not representable (the
       engine names sprites by resource index), so it is counted inert and
       still does not advance. */
    jg_runtime *rt2 = jg_runtime_create(&ops);
    CHECK(rt2 != NULL);
    buf_t blk2; memset(&blk2, 0, sizeof blk2);
    tag(&blk2, 22);
    put16(&blk2, 0x8B03);
    put16(&blk2, 0);
    put16(&blk2, 0x1234);         /* sprite offset */
    put16(&blk2, 0x5678);         /* sprite segment */
    put8(&blk2, 1);               /* gate +0x0A = 1 */
    put8(&blk2, 0);               /* +0x0B pad */
    payload_ctx pc2 = { blk2.b, blk2.n, 0x8B17 };
    jg_runtime_ops ops2 = ops;
    ops2.ctx = &pc2;
    jg_runtime *rt3 = jg_runtime_create(&ops2);
    CHECK(rt3 != NULL);
    memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    CHECK(jg_script_exec(rt3, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o3 = jg_runtime_objects_mut(rt3);
    CHECK(o3[0].beh_kind == 22);
    jg_runtime_behaviour_tick(rt3, 100);
    CHECK(o3[0].beh_kind == 22);
    CHECK(jg_runtime_behaviour_inert(rt3) >= 1);

    jg_runtime_destroy(rt3);
    jg_runtime_destroy(rt2);
    jg_runtime_destroy(rt);
    return 0;
}

/* kind 16 (S_041 interval) followed by kind 5 (curve move): the same curve
   interpolator the builtin-90/91 path uses (jg_sprite_path_step). */
static int test_behaviour_timed_curve(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 16); put16(&blk, 0x20); put16(&blk, 0);        /* interval 25 ms */
    tag(&blk, 5);
    put16(&blk, 0x21);               /* steps 10 */
    put16(&blk, 0);                  /* relative = 0 */
    put16(&blk, 0x22); put16(&blk, 0x23);   /* P1 (50, 50) */
    put16(&blk, 0x24); put16(&blk, 0x25);   /* P2 (100, 100) */
    /* runtime fields: P0x,P0y,P1x,P1y,P2x,P2y,t,steps */
    for (int i = 0; i < 8; i++) put16(&blk, 0);

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x20, 25);
    jg_runtime_var_set(rt, 0x21, 10);
    jg_runtime_var_set(rt, 0x22, 50);
    jg_runtime_var_set(rt, 0x23, 50);
    jg_runtime_var_set(rt, 0x24, 100);
    jg_runtime_var_set(rt, 0x25, 100);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_kind == 5);               /* kind 16 chained into kind 5 */
    /* 45b2 case 0x10 calls S_041, i.e. TIMER B (+0x1C/+0x14), and both kind 5
       (1868) and kind 9 (3f34) run on timer B. The pair used to be inverted
       here, which only worked while kind 9 read timer A. */
    CHECK(o[0].interval_b == 25);
    CHECK(o[0].x == 0 && o[0].y == 0);

    CHECK(jg_runtime_behaviour_tick(rt, 24) == 0);
    CHECK(jg_runtime_behaviour_tick(rt, 25) == 1);   /* first curve step */
    CHECK(o[0].x == 9 && o[0].y == 9);
    for (uint32_t t = 50; t <= 250; t += 25)
        jg_runtime_behaviour_tick(rt, t);
    CHECK(o[0].x == 100 && o[0].y == 100);           /* reached P2 */
    CHECK(o[0].beh_data == NULL);

    jg_runtime_destroy(rt);
    return 0;
}

/* Unknown record kinds are inert: no crash, no movement, counted. */
static int test_behaviour_unknown_inert(void) {
    buf_t blk; memset(&blk, 0, sizeof blk);
    tag(&blk, 23); put16(&blk, 0); put16(&blk, 0);           /* unknown kind */

    payload_ctx pc = { blk.b, blk.n, 0x8B17 };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    ops.res_data = payload_cb;
    ops.ctx = &pc;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x05); put16(&b, 0x8B16); put16(&b, 0x8B17); put16(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].beh_data != NULL);
    CHECK(jg_runtime_behaviour_inert(rt) == 1);       /* enter dispatch */
    CHECK(jg_runtime_behaviour_tick(rt, 10) == 0);    /* tick skipped it */
    CHECK(o[0].x == 0 && o[0].y == 0);
    CHECK(jg_runtime_behaviour_inert(rt) >= 2);

    jg_runtime_destroy(rt);
    return 0;
}

/* Tag 0x3B/0x3C are WIN.INI profile slot load/save, NOT object binding: they
   must not create objects, and without a profile store the slot keeps the
   value the script preset. */
static int test_profile_ops(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_var_set(rt, 0x30, 7);

    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x3B);                /* load: {tag, slot, key, file, cipher, kind} */
    put16(&b, 0x30); put16(&b, 0x8052); put16(&b, 0x8008);
    put8(&b, 0); put8(&b, 0);
    tag(&b, 0x3C);                /* save */
    put16(&b, 0x30); put16(&b, 0x8052); put16(&b, 0x8008);
    put8(&b, 0); put8(&b, 0);
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    CHECK(jg_runtime_object_count(rt) == 0);
    CHECK(jg_runtime_var_get(rt, 0x30) == 7);
    jg_runtime_destroy(rt);
    return 0;
}

/* Tag 0x19 (S_004) sets the object mirror/direction flag. */
static int test_mirror(void) {
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x19);               /* mirror: slot 0x20 (holds the handle), value 1 */
    put16(&b, 0x20); put8(&b, 1); put8(&b, 0);
    end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    CHECK(jg_runtime_object_create(rt, 46, 46, 15) != NULL);
    jg_runtime_var_set(rt, 0x20, 46);        /* slot -> handle */
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].handle == 46 && o[0].mirror == true);
    jg_runtime_destroy(rt);
    return 0;
}

/* Every uid resolves to type 15 for this test (stand-in for RESGETTYPE). */
static int16_t all_type15_cb(void *ctx, uint16_t uid) { (void)ctx; (void)uid; return 15; }

/* Create/destroy tags. 0x02 = {tag, uid} creates the resource object; the
   handle is the resource index and the uid literal is handle + 0x8ACF, so a
   literal 0x8AEF resolves to handle 0x20. */
static int test_objects(void) {
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x02);               /* create 0x8AEF -> handle 0x20 */
    put16(&b, 0x8AEF);
    tag(&b, 0x03);               /* destroy it again */
    put16(&b, 0x8AEF);
    end(&b);

    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    CHECK(jg_runtime_object_count(rt) == 1);
    const jg_object *o = jg_runtime_objects(rt);
    CHECK(o[0].handle == 0x20 && o[0].uid == 0x8AEF);
    CHECK(o[0].res1 == 0x20 && o[0].res1_type == 15);
    CHECK(o[0].alive == false);                  /* 0x03 destroyed it */

    jg_runtime_destroy(rt);
    return 0;
}

/* Sprite move (0x24 relative, 0x3F absolute). */
static int test_sprite_move(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    buf_t b; memset(&b, 0, sizeof b);
    jg_error e;

    CHECK(jg_runtime_object_create(rt, 0x10, 0x10, 15) != NULL);
    jg_runtime_var_set(rt, 0x10, 0x10);  /* slot -> its own handle */

    jg_runtime_var_set(rt, 0x20, 100);   /* dx */
    jg_runtime_var_set(rt, 0x21, 50);    /* dy */
    memset(&b, 0, sizeof b);
    tag(&b, 0x24); put16(&b, 0x10); put16(&b, 0x20); put16(&b, 0x21);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_objects(rt)[0].x == 100);
    CHECK(jg_runtime_objects(rt)[0].y == 50);

    jg_runtime_var_set(rt, 0x22, 200);   /* new x */
    jg_runtime_var_set(rt, 0x23, 300);   /* new y */
    memset(&b, 0, sizeof b);
    tag(&b, 0x3F); put16(&b, 0x10); put16(&b, 0x22); put16(&b, 0x23);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_objects(rt)[0].x == 200);
    CHECK(jg_runtime_objects(rt)[0].y == 300);

    jg_runtime_destroy(rt);
    return 0;
}

/* Timer (0x13) and event (0x0C) tables. */
static int test_timers_events(void) {
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x13);               /* timer */
    put16(&b, 5);                /* idx */
    put16(&b, 99);               /* val */
    put16(&b, 1000); put16(&b, 0); /* delay = 1000 (literal) */
    put8(&b, 0); put8(&b, 0);    /* mode=literal, flags */
    tag(&b, 0x0C);               /* event bind */
    put16(&b, 3);                /* idx */
    put16(&b, 42);               /* val */
    put8(&b, 0); put8(&b, 0); put8(&b, 0); put8(&b, 0); put8(&b, 0); /* slot A */
    end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_set_time(rt, 5000);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    CHECK(jg_runtime_timer_count(rt) == 1);
    const jg_timer *t = jg_runtime_timers(rt);
    CHECK(t[0].idx == 5 && t[0].val == 99 && t[0].delay == 1000);
    CHECK(t[0].deadline == 6000);

    const jg_event_slot *ev = jg_runtime_events(rt);
    CHECK(ev[3].slot[0] == 42 && ev[3].flag == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* Timer polling (one-shot vs periodic). */
static int test_poll_timers(void) {
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x13);               /* timer */
    put16(&b, 5); put16(&b, 62); /* idx, fn */
    put16(&b, 100); put16(&b, 0);/* delay = 100 literal */
    put8(&b, 0); put8(&b, 0);    /* mode literal, flags 0 (one-shot) */
    end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    jg_runtime_set_time(rt, 1000);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    uint16_t fns[4];
    CHECK(jg_runtime_poll_timers(rt, 1050, fns, 4) == 0);   /* not yet */
    CHECK(jg_runtime_poll_timers(rt, 1100, fns, 4) == 1);   /* fires */
    CHECK(fns[0] == 62);
    CHECK(jg_runtime_timer_count(rt) == 0);                  /* removed */

    /* periodic: flags != 0 re-arms */
    memset(&b, 0, sizeof b);
    tag(&b, 0x13);
    put16(&b, 5); put16(&b, 63);
    put16(&b, 100); put16(&b, 0);
    put8(&b, 0); put8(&b, 1);    /* periodic */
    end(&b);
    jg_runtime_set_time(rt, 1000);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_poll_timers(rt, 1100, fns, 4) == 1);
    CHECK(fns[0] == 63);
    CHECK(jg_runtime_timer_count(rt) == 1);                  /* still armed */
    CHECK(jg_runtime_timers(rt)[0].deadline == 1200);
    CHECK(jg_runtime_poll_timers(rt, 1200, fns, 4) == 1);    /* fires again */

    jg_runtime_destroy(rt);
    return 0;
}

/* iskeydown (builtin 47) reads the runtime key state. */
static int test_iskeydown(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);

    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 47); e_imm(&b, 0x25); e_call(&b, 1); e_end(&b);

    int32_t out = 0;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 0);  /* not down */

    jg_runtime_set_key(rt, 0x25, true);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 1);  /* down */

    jg_runtime_set_key(rt, 0x25, false);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 0);  /* released */

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 111 (FUN_1008_3604): the mouse-over handler. It registers a type-14
   command stream (by handle; 0 detaches), pushes back the previously
   registered handle, and turns pointer motion into enter/leave notifications
   for that stream. Nothing is drawn. */
typedef struct {
    uint16_t handler, second;       /* handles whose resource is type 14 */
    uint16_t hit;                   /* object handle under the pointer */
    int calls;
    uint16_t fn[8];
    int32_t arg0[8], arg1[8];
    int32_t slot0[8], slot1[8];     /* uid 0x13FE / 0x13FF as the callee sees it */
    jg_runtime *rt;
    /* re-entrancy probe: on dispatched call number `reenter_at`, the handler
       itself installs `reenter_handle` (what a real hover handler can do) */
    int      reenter_at;
    uint16_t reenter_handle;
    int      reenter_done;
} cursor_log;

static int32_t builtin1(jg_runtime *rt, int32_t fn, int32_t a0);

static int16_t cursor_res_type(void *ctx, uint16_t uid) {
    cursor_log *c = ctx;
    uint16_t handle = (uint16_t)(uid + 0x7531);   /* id2handle */
    return (handle == c->handler || handle == c->second) ? 14 : 1;
}

/* Only the box x 10..19, y 10..19 is over an object. */
static uint16_t cursor_hit_test(void *ctx, int32_t x, int32_t y) {
    cursor_log *c = ctx;
    return (x >= 10 && x < 20 && y >= 10 && y < 20) ? c->hit : 0;
}

static void cursor_script(void *ctx, uint16_t fn, const int32_t *args,
                          uint16_t argc) {
    cursor_log *c = ctx;
    if (c->calls < 8) {
        c->fn[c->calls] = fn;
        c->arg0[c->calls] = argc > 0 ? args[0] : -1;
        c->arg1[c->calls] = argc > 1 ? args[1] : -1;
        c->slot0[c->calls] = (int32_t)jg_runtime_var_get(c->rt, 0x13FE);
        c->slot1[c->calls] = (int32_t)jg_runtime_var_get(c->rt, 0x13FF);
    }
    c->calls++;
    if (!c->reenter_done && c->reenter_at >= 0 &&
        c->calls == c->reenter_at + 1) {
        c->reenter_done = 1;
        (void)builtin1(c->rt, 111, c->reenter_handle);
    }
}

/* Call builtin `fn` with one immediate argument; returns its result. */
static int32_t builtin1(jg_runtime *rt, int32_t fn, int32_t a0) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, fn); e_imm(&b, a0); e_call(&b, 1); e_end(&b);
    int32_t out = -1;
    if (expr_eval(rt, b.b, b.n, &out) != 0) return -1;
    return out;
}

/* Call builtin `fn` with `argc` immediate arguments, the way a script pushes
   them (function word first, then the arguments left to right). */
static int32_t builtin_n(jg_runtime *rt, int32_t fn, const int32_t *args,
                         uint16_t argc) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, fn);
    for (uint16_t i = 0; i < argc; i++) e_imm(&b, args[i]);
    e_call(&b, argc); e_end(&b);
    int32_t out = -1;
    if (expr_eval(rt, b.b, b.n, &out) != 0) return -1;
    return out;
}

static int test_builtin_cursor(void) {
    cursor_log c;
    memset(&c, 0, sizeof c);
    c.reenter_at = -1;
    c.handler = 0x40;      /* JUNGMAIN's shipped handler is resource 64 */
    c.second  = 0x48;
    c.hit     = 0x47;      /* object handle under the pointer */

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.res_type    = cursor_res_type;
    ops.hit_test    = cursor_hit_test;
    ops.call_script = cursor_script;
    ops.ctx = &c;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    c.rt = rt;

    /* Attach: nothing was registered, so the pushed result is 0. */
    CHECK(builtin1(rt, 111, c.handler) == 0);
    CHECK(jg_runtime_cursor_script(rt) == c.handler);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);   /* no position reported yet */

    /* Re-attach another type-14 handle: the previous one comes back. */
    CHECK(builtin1(rt, 111, c.second) == c.handler);
    CHECK(jg_runtime_cursor_script(rt) == c.second);

    /* A handle whose resource is not type 14 is ignored: the result and the
       registration are unchanged (1008:3604 returns early). */
    CHECK(builtin1(rt, 111, 0x50) == c.second);
    CHECK(jg_runtime_cursor_script(rt) == c.second);

    /* Detach (0) pushes the previous handle too and clears the state. */
    CHECK(builtin1(rt, 111, 0) == c.second);
    CHECK(jg_runtime_cursor_script(rt) == 0);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);

    /* With no handler registered pointer motion is ignored (30ae gates it). */
    jg_runtime_set_mouse(rt, 15, 15);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);

    /* Attach again: the registration re-tests the last reported position (the
       original primes from GetCursorPos), so the enter is reported before any
       further move, with the object in uid 0x13FE and the flag in 0x13FF. */
    CHECK(builtin1(rt, 111, c.handler) == 0);
    CHECK(jg_runtime_cursor_hover(rt) == c.hit);
    CHECK(jg_runtime_cursor_dispatch(rt) == 1);
    CHECK(c.calls == 1);
    CHECK(c.fn[0] == c.handler && c.arg0[0] == c.hit && c.arg1[0] == 1);
    CHECK(c.slot0[0] == c.hit && c.slot1[0] == 1);

    /* Moving within the same object reports nothing. */
    jg_runtime_set_mouse(rt, 16, 16);
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);
    CHECK(c.calls == 1);

    /* Moving off reports the leave, naming the object that left. */
    jg_runtime_set_mouse(rt, 100, 100);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    CHECK(jg_runtime_cursor_dispatch(rt) == 1);
    CHECK(c.calls == 2);
    CHECK(c.fn[1] == c.handler && c.arg0[1] == c.hit && c.arg1[1] == 0);

    /* Two moves before a dispatch queue two records, in move order. */
    jg_runtime_set_mouse(rt, 15, 15);         /* enter */
    jg_runtime_set_mouse(rt, 100, 100);       /* leave */
    CHECK(jg_runtime_cursor_dispatch(rt) == 2);
    CHECK(c.calls == 4);
    CHECK(c.arg1[2] == 1 && c.arg0[2] == c.hit);
    CHECK(c.arg1[3] == 0 && c.arg0[3] == c.hit);
    CHECK(c.slot0[2] == c.hit && c.slot1[2] == 1);

    /* Re-attaching while an object is hovered reports it leaving the OLD
       handler, then re-tests the position for the new one. */
    jg_runtime_set_mouse(rt, 15, 15);
    CHECK(jg_runtime_cursor_dispatch(rt) == 1);
    int base = c.calls;                        /* 4 */
    CHECK(builtin1(rt, 111, c.second) == c.handler);
    CHECK(jg_runtime_cursor_dispatch(rt) == 2);
    CHECK(c.fn[base] == c.handler && c.arg0[base] == c.hit &&
          c.arg1[base] == 0);
    CHECK(c.fn[base + 1] == c.second && c.arg0[base + 1] == c.hit &&
          c.arg1[base + 1] == 1);
    CHECK(jg_runtime_cursor_hover(rt) == c.hit);

    /* Detaching with an object hovered reports the leave, then stops. */
    CHECK(builtin1(rt, 111, 0) == c.second);
    CHECK(jg_runtime_cursor_dispatch(rt) == 1);
    CHECK(c.fn[base + 2] == c.second && c.arg1[base + 2] == 0);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    jg_runtime_set_mouse(rt, 15, 15);
    CHECK(jg_runtime_cursor_hover(rt) == 0);
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* A dispatched hover handler may itself call builtin 111. The original's
   drain (1008:35de) iterates the LIVE count and clears it only afterwards, so a
   post made during the drain is appended and runs in the same drain; a
   clear-first loop would let that post overwrite a pending record and run it
   twice. This pins the ordering: pending leave+enter first, then the records
   the handler's own re-attach posts. */
static int test_builtin_cursor_reentrant(void) {
    cursor_log c;
    memset(&c, 0, sizeof c);
    c.reenter_at = -1;
    c.handler = 0x40;
    c.second  = 0x48;
    c.hit     = 0x47;

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.res_type    = cursor_res_type;
    ops.hit_test    = cursor_hit_test;
    ops.call_script = cursor_script;
    ops.ctx = &c;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    c.rt = rt;

    CHECK(builtin1(rt, 111, c.handler) == 0);
    jg_runtime_set_mouse(rt, 100, 100);        /* off: nothing hovered */
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);

    /* Queue leave + enter, then re-attach from inside the first dispatch. */
    jg_runtime_set_mouse(rt, 15, 15);          /* enter  (record 0) */
    jg_runtime_set_mouse(rt, 100, 100);        /* leave  (record 1) */
    jg_runtime_set_mouse(rt, 15, 15);          /* enter  (record 2) */
    c.reenter_at = 0;                          /* first dispatched call */
    c.reenter_handle = c.second;

    /* 3 pending + the 2 the handler's re-attach posts (leave old, enter new). */
    CHECK(jg_runtime_cursor_dispatch(rt) == 5);
    CHECK(c.calls == 5);
    CHECK(c.fn[0] == c.handler && c.arg1[0] == 1);   /* pending enter  */
    CHECK(c.fn[1] == c.handler && c.arg1[1] == 0);   /* pending leave  */
    CHECK(c.fn[2] == c.handler && c.arg1[2] == 1);   /* pending enter  */
    CHECK(c.fn[3] == c.handler && c.arg1[3] == 0);   /* leave, old     */
    CHECK(c.fn[4] == c.second  && c.arg1[4] == 1);   /* enter, new     */
    CHECK(jg_runtime_cursor_script(rt) == c.second);
    CHECK(jg_runtime_cursor_hover(rt) == c.hit);
    CHECK(jg_runtime_cursor_dispatch(rt) == 0);      /* nothing left */

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 107 (FUN_1008_5066): `107(slot, field, vk)` writes one u16 VK word
   of an action chord at DS:0x3C + slot*12. The shipped sites always walk the
   fields in the order 3,5,7,6,1,2, which is record word 0..5. */
static int test_builtin_107(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);

    /* Nothing is bound yet. */
    for (unsigned slot = 0; slot < JG_CHORD_SLOTS; slot++)
        for (unsigned w = 0; w < JG_CHORD_WORDS; w++)
            CHECK(jg_runtime_chord_word(rt, slot, w) == 0);

    /* The shipped walk for both players: field order 3,5,7,6,1,2 with the
       distinct VK values of each player's key config (BUGD res449 shape). */
    static const int32_t field[6] = { 3, 5, 7, 6, 1, 2 };
    static const int32_t vk[2][6] = {
        { 0x25, 0x26, 0x27, 0x28, 0x58, 0x5A },   /* arrows, X, Z */
        { 0x25, 0x26, 0x27, 0x28, 0x43, 0x31 },   /* arrows, C, 1 */
    };
    for (uint16_t slot = 0; slot < JG_CHORD_SLOTS; slot++) {
        for (int i = 0; i < 6; i++) {
            const int32_t args[3] = { slot, field[i], vk[slot][i] };
            CHECK(builtin_n(rt, 107, args, 3) == 0);   /* all sites discard */
        }
        for (unsigned w = 0; w < JG_CHORD_WORDS; w++)
            CHECK(jg_runtime_chord_word(rt, slot, w) == (uint16_t)vk[slot][w]);
    }

    /* Position 4 is unused by the original (it falls out of the if-chain and
       writes nothing); neither is any other field number. */
    const int32_t field4[3] = { 0, 4, 0x3B };
    CHECK(builtin_n(rt, 107, field4, 3) == 0);
    for (unsigned w = 0; w < JG_CHORD_WORDS; w++)
        CHECK(jg_runtime_chord_word(rt, 0, w) == (uint16_t)vk[0][w]);
    const int32_t field_hi[3] = { 1, 8, 0x3B };
    CHECK(builtin_n(rt, 107, field_hi, 3) == 0);
    for (unsigned w = 0; w < JG_CHORD_WORDS; w++)
        CHECK(jg_runtime_chord_word(rt, 1, w) == (uint16_t)vk[1][w]);

    /* Slot 2 (and any other) is not a chord record: ignored, cells unchanged. */
    const int32_t slot2[3] = { 2, 3, 0x41 };
    CHECK(builtin_n(rt, 107, slot2, 3) == 0);
    CHECK(jg_runtime_chord_word(rt, 0, 0) == (uint16_t)vk[0][0]);
    CHECK(jg_runtime_chord_word(rt, 1, 0) == (uint16_t)vk[1][0]);

    /* The chord word is a word: the wrapper pops a word and stores it, so a
       value with high bits set keeps its low 16 only. */
    const int32_t trunc[3] = { 1, 5, 0x10041 };
    CHECK(builtin_n(rt, 107, trunc, 3) == 0);
    CHECK(jg_runtime_chord_word(rt, 1, 1) == 0x0041);

    /* Fewer than three arguments is a no-op (the original pops three words
       unconditionally; no shipped site passes fewer). */
    const int32_t two[2] = { 0, 3 };
    CHECK(builtin_n(rt, 107, two, 2) == 0);
    CHECK(jg_runtime_chord_word(rt, 0, 0) == (uint16_t)vk[0][0]);

    /* Out-of-range reads never fault. */
    CHECK(jg_runtime_chord_word(rt, 2, 0) == 0);
    CHECK(jg_runtime_chord_word(rt, 0, 6) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 137 (1008:1a3a -> FUN_1008_488e(mode, player)): `137(player, mode)`
   attaches (mode != 0) or releases (mode 0) one player's input device. All 5
   shipped sites pass (player, 1). */
static int test_builtin_137(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);

    /* No device is attached before the first call, for either player. */
    for (unsigned p = 0; p < JG_INPUT_SLOTS; p++) {
        jg_input_device d = jg_runtime_input_device(rt, p);
        CHECK(d.status == 0);
        CHECK(d.type == 0);
    }

    /* Attach both players the way the minigames do (mode 1). The device kind
       is the keyboard stub: the original reads it from the WIN.INI profile. */
    const int32_t attach0[2] = { 0, 1 };
    CHECK(builtin_n(rt, 137, attach0, 2) == 0);
    const int32_t attach1[2] = { 1, 1 };
    CHECK(builtin_n(rt, 137, attach1, 2) == 0);
    for (unsigned p = 0; p < JG_INPUT_SLOTS; p++) {
        jg_input_device d = jg_runtime_input_device(rt, p);
        CHECK(d.status == 1);
        CHECK(d.type == JG_INPUT_TYPE_KEYBOARD);
    }

    /* Release player 0 only: player 1 stays attached (each player has its own
       slot, DS:0x44BA + player*0x200). */
    const int32_t release0[2] = { 0, 0 };
    CHECK(builtin_n(rt, 137, release0, 2) == 0);
    CHECK(jg_runtime_input_device(rt, 0).status == 0);
    CHECK(jg_runtime_input_device(rt, 1).status == 1);

    /* Any non-zero mode attaches, exactly as the original tests mode != 0. */
    const int32_t reattach[2] = { 0, 2 };
    CHECK(builtin_n(rt, 137, reattach, 2) == 0);
    CHECK(jg_runtime_input_device(rt, 0).status == 1);

    /* Player 2 has no device slot: ignored, and the two real slots are
       untouched. */
    const int32_t player2[2] = { 2, 0 };
    CHECK(builtin_n(rt, 137, player2, 2) == 0);
    CHECK(jg_runtime_input_device(rt, 0).status == 1);
    CHECK(jg_runtime_input_device(rt, 1).status == 1);
    jg_input_device none = jg_runtime_input_device(rt, 2);
    CHECK(none.type == 0 && none.status == 0);

    /* Fewer than two arguments is a no-op (release would otherwise read an
       absent mode word). */
    const int32_t one[1] = { 0 };
    CHECK(builtin_n(rt, 137, one, 1) == 0);
    CHECK(jg_runtime_input_device(rt, 0).status == 1);

    jg_runtime_destroy(rt);
    return 0;
}

/* FUN_1008_488e's real body: the DS:0x48CB owner map is written on every
   call, mode 0 is release-only, and an attach also releases the *other*
   player's binding when that slot still owns it. Actions come from the slot's
   +0x1FF base byte: a keyboard device binds/unbinds action base-1 through
   4fde, which is the key-action layer, so a stale binding is observable as a
   key that still dispatches after a player switch. */
static int test_builtin_137_semantics(void) {
    call_log log;
    memset(&log, 0, sizeof log);
    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = mock_script;
    ops.ctx = &log;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    log.rt = rt;

    /* Two chord records: action 0 on vk 0x46, action 1 on vk 0x56. */
    static const int32_t field[6] = { 3, 5, 7, 6, 1, 2 };
    for (int i = 0; i < 6; i++) {
        const int32_t a[3] = { 0, field[i], i == 0 ? 0x46 : 0x56 };
        CHECK(builtin_n(rt, 107, a, 3) == 0);
    }
    const int32_t chord1[3] = { 1, field[0], 0x56 };
    CHECK(builtin_n(rt, 107, chord1, 3) == 0);

    /* Open both device slots: player 0 keyboard base 1 (action 0), player 1
       keyboard base 2 (action 1). The +0x1FB kind for the keyboard is 2. */
    jg_runtime_input_set_device(rt, 0, JG_INPUT_KIND_KEYBOARD, 1);
    jg_runtime_input_set_device(rt, 1, JG_INPUT_KIND_KEYBOARD, 2);
    CHECK(jg_runtime_input_device(rt, 0).base == 1);

    /* Player 0 attaches: binds action 0 (base-1) and writes owner[1] = 0. */
    const int32_t attach0[2] = { 0, 1 };
    CHECK(builtin_n(rt, 137, attach0, 2) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 0);      /* bound: dispatched */
    jg_runtime_input_key_up(rt, 0x46);

    /* Player 1 attaches: the other-player guard passes (owner[1] == 0 == the
       other player), so player 0's action is unbound. Its key no longer
       dispatches, and player 1's own action 1 does. */
    const int32_t attach1[2] = { 1, 1 };
    CHECK(builtin_n(rt, 137, attach1, 2) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 1);      /* stale binding gone */
    CHECK(jg_runtime_input_key_down(rt, 0x56) == 0);

    /* Guard: with the owner byte pointing at the *wrong* player the unbind is
       skipped, so a re-attach leaves the other player's binding alone. */
    CHECK(builtin_n(rt, 137, attach0, 2) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 0);      /* player 0 bound */
    jg_runtime_input_key_up(rt, 0x46);
    jg_runtime_input_set_owner(rt, 1, 1);                 /* owner[1] = 1, not 0 */
    CHECK(builtin_n(rt, 137, attach1, 2) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 0);      /* still bound */
    jg_runtime_input_key_up(rt, 0x46);

    /* Mode 0 is release-only: it still writes the owner map (back to player 0)
       but never unsets the other player's binding. */
    const int32_t release0[2] = { 0, 0 };
    CHECK(builtin_n(rt, 137, release0, 2) == 0);
    CHECK(jg_runtime_input_device(rt, 0).status == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x56) == 0);      /* player 1 keeps it */
    jg_runtime_input_key_up(rt, 0x56);

    /* Joystick kinds are 3d06 / 73fe stubs: an attach of kind 1 or 5 binds
       nothing of its own. Action 1 gets a second chord word (vk 0x48) so the
       binding is observable; builtin 107 only models the two player chords
       (slots 0/1), which is also the only action range the engine needs. */
    static const int32_t chord1b[3] = { 1, 5, 0x48 };     /* field 5 -> down */
    CHECK(builtin_n(rt, 107, chord1b, 3) == 0);
    jg_runtime_input_set_device(rt, 0, JG_INPUT_KIND_JOY1, 2);   /* action 1 */
    const int32_t attach0_joy[2] = { 0, 1 };
    CHECK(builtin_n(rt, 137, attach0_joy, 2) == 0);        /* own: 3d06 stub */
    CHECK(jg_runtime_input_key_down(rt, 0x48) == 1);      /* action 1 not bound */

    /* As the *other* player, a joystick slot makes an attach unbind nothing:
       bind action 1 by hand, then attach the keyboard player (own action 0)
       and check the binding is untouched. With a keyboard kind in that slot
       the same attach sweeps it -- the difference the kind byte makes. */
    jg_runtime_input_bind(rt, 1, 1);
    CHECK(jg_runtime_input_key_down(rt, 0x48) == 0);
    jg_runtime_input_key_up(rt, 0x48);
    jg_runtime_input_set_device(rt, 0, JG_INPUT_KIND_JOY5, 2);
    jg_runtime_input_set_device(rt, 1, JG_INPUT_KIND_KEYBOARD, 1);
    CHECK(builtin_n(rt, 137, attach1, 2) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x48) == 0);      /* stub: still bound */
    jg_runtime_input_key_up(rt, 0x48);

    jg_runtime_input_set_device(rt, 0, JG_INPUT_KIND_KEYBOARD, 2);
    CHECK(builtin_n(rt, 137, attach1, 2) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x48) == 1);      /* keyboard: unbound */

    jg_runtime_destroy(rt);
    return 0;
}

/* Tag 0x1E: FUN_1008_ea92 queues one deferred script call and FUN_1008_35de
   drains the queue once per main-loop iteration. The record's three words are
   uid-space: the handler arrives as a handle and the queue stores it back as a
   uid, so a handler held in a frame local or a static global works the same as
   a plain uid word. The drain re-resolves the handler uid to its resource index,
   parks the two argument values in frame slots 0x13FE/0x13FF (FUN_1008_c63e's
   argument slots) and runs it. This is the mechanism behaviour kind 21 needs. */
typedef struct {
    int calls;
    uint16_t fn[8];
    int32_t arg0[8], arg1[8];
    int32_t slot0[8], slot1[8];     /* uid 0x13FE / 0x13FF as the callee sees it */
    jg_runtime *rt;
    /* a handler that posts again while the drain is running */
    int      repost_at;             /* repost while handling call repost_at+1 */
    uint16_t repost_target, repost_arg1, repost_arg2;
    bool     reposted;
} event_log;

static void event_script(void *ctx, uint16_t fn, const int32_t *args,
                         uint16_t argc) {
    event_log *l = ctx;
    if (l->calls < 8) {
        l->fn[l->calls] = fn;
        l->arg0[l->calls] = argc > 0 ? args[0] : -1;
        l->arg1[l->calls] = argc > 1 ? args[1] : -1;
        l->slot0[l->calls] = (int32_t)jg_runtime_var_get(l->rt, 0x13FE);
        l->slot1[l->calls] = (int32_t)jg_runtime_var_get(l->rt, 0x13FF);
    }
    l->calls++;
    if (!l->reposted && l->repost_at >= 0 && l->calls == l->repost_at + 1) {
        l->reposted = true;
        jg_runtime_post_event(l->rt, l->repost_target, l->repost_arg1,
                              l->repost_arg2);
    }
}

/* One 8-byte tag-0x1E record: {tag, target word, arg1 word, arg2 word}. */
static size_t script_post(buf_t *b, uint16_t target, uint16_t arg1,
                          uint16_t arg2) {
    tag(b, 0x1E);
    put16(b, target);
    put16(b, arg1);
    put16(b, arg2);
    return 8;
}

/* Builtin 120 (1008:155a -> JUNGS01 S_076): a whole-window scroll. The
   shipped sites are JUNGBUGD res0994/res1022 `120 0 8` and JUNGPINB res0607
   `120 2 0`, all argc 2 and all statement position -- the wrapper's result is
   the callee's unset AX, so nothing reads it. The engine models it as a
   documented no-op: no window, no DC, and whole frames are re-composited every
   tick, so there is no scroll to perform. The test pins that shape: the call
   answers 0, posts nothing and arms nothing. */
static int test_builtin_120(void) {
    event_log l;
    memset(&l, 0, sizeof l);
    l.repost_at = -1;
    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = event_script;
    ops.ctx = &l;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    l.rt = rt;

    /* Both shipped argument shapes, and both engines' conventions: argc 2. */
    const int32_t bugd[2] = { 0, 8 };
    CHECK(builtin_n(rt, 120, bugd, 2) == 0);
    const int32_t pinb[2] = { 2, 0 };
    CHECK(builtin_n(rt, 120, pinb, 2) == 0);

    /* Being a scroll, it touches nothing the rest of the runtime owns. */
    CHECK(l.calls == 0);                        /* no script called */
    CHECK(jg_runtime_event_dispatch(rt) == 0);  /* no event posted */
    CHECK(jg_runtime_timer_count(rt) == 0);     /* no timer armed */
    CHECK(jg_runtime_object_count(rt) == 0);    /* no object created */

    /* Too few arguments is a no-op like every other builtin. */
    const int32_t one[1] = { 0 };
    CHECK(builtin_n(rt, 120, one, 1) == 0);

    jg_runtime_destroy(rt);
    return 0;
}

static int test_tag1e_queue(void) {
    event_log l;
    memset(&l, 0, sizeof l);
    l.repost_at = -1;

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = event_script;
    ops.ctx = &l;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    l.rt = rt;

    /* Argument words: two statics holding the argument values, which is how a
       record passes a value the poster has to resolve. */
    jg_runtime_var_set(rt, 0x0100, 7);
    jg_runtime_var_set(rt, 0x0101, 9);

    jg_error e;
    buf_t b;

    /* (a) plain uid word: 0x8B40 is the uid of handle 0x71 (113), the record
       shape the dossier decodes. The call is queued, not run, until the drain. */
    memset(&b, 0, sizeof b);
    script_post(&b, 0x8B40, 0x0100, 0x0101);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(l.calls == 0);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(l.calls == 1);
    CHECK(l.fn[0] == 0x71);                         /* resource index */
    CHECK(l.arg0[0] == 7 && l.arg1[0] == 9);
    CHECK(l.slot0[0] == 7 && l.slot1[0] == 9);      /* frame slots 0 and 1 */
    CHECK(jg_runtime_event_dispatch(rt) == 0);      /* queue cleared */

    /* (b) a frame local holding a handler handle (uid + 0x7531: handle 0x97
       is uid 0x8B66): the poster turns the handle back into that uid. */
    jg_runtime_var_set(rt, 0x1400, 0x0097);
    memset(&b, 0, sizeof b);
    script_post(&b, 0x1400, 0x0100, 0x0101);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(l.fn[1] == 0x97);
    CHECK(l.slot0[1] == 7 && l.slot1[1] == 9);

    /* (c) a static global holding a handler handle: global 0x0021 is what
       JUNGMAIN res559 posts to. */
    jg_runtime_var_set(rt, 0x0021, 0x001F);
    memset(&b, 0, sizeof b);
    script_post(&b, 0x0021, 0x0100, 0x0101);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(l.fn[2] == 0x1F);

    /* A handler that posts while the drain runs is appended to the same pass
       (1008:35de reads the live count and clears it afterwards). */
    l.repost_at = l.calls;                          /* the next dispatched call */
    l.repost_target = (uint16_t)(0x8ACF + 0x60);    /* handler uid of handle 0x60 */
    l.repost_arg1 = 0x0100;
    l.repost_arg2 = 0x0101;
    memset(&b, 0, sizeof b);
    script_post(&b, 0x8B40, 0x0100, 0x0101);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_event_dispatch(rt) == 2);
    CHECK(l.reposted);
    CHECK(l.fn[3] == 0x71);
    CHECK(l.fn[4] == 0x60);
    CHECK(l.slot0[4] == 7 && l.slot1[4] == 9);
    CHECK(jg_runtime_event_dispatch(rt) == 0);
    l.repost_at = -1;

    /* A target word that resolves to handler uid 0 names no script and is not
       queued at all (the poster's guard). */
    jg_runtime_var_set(rt, 0x0022, 0x7531);
    memset(&b, 0, sizeof b);
    script_post(&b, 0x0022, 0x0100, 0x0101);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    int before = l.calls;
    CHECK(jg_runtime_event_dispatch(rt) == 0);
    CHECK(l.calls == before);

    /* The mouse leave handle is uid 0x8ACF; it is queued but resolves to
       handle 0, so the drain skips it. */
    memset(&b, 0, sizeof b);
    script_post(&b, 0x8ACF, 0x0100, 0x0101);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_event_dispatch(rt) == 0);
    CHECK(l.calls == before);

    /* The 40-record cap drops: the original raises fatal error 0x70 instead,
       the engine's queue is bounded (documented divergence in runtime.c). */
    for (int i = 0; i < 41; i++)
        jg_runtime_post_event(rt, 0x8B40, 0x0100, 0x0101);
    before = l.calls;
    CHECK(jg_runtime_event_dispatch(rt) == 40);
    CHECK(l.calls == before + 40);
    CHECK(jg_runtime_event_dispatch(rt) == 0);
    jg_runtime_post_event(rt, 0x8B40, 0x0100, 0x0101);   /* room again */
    CHECK(jg_runtime_event_dispatch(rt) == 1);

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtins through the runtime's expression environment. */
static int expr_eval(jg_runtime *rt, const uint8_t *buf, size_t n, int32_t *out) {
    jg_error e;
    return jg_expr_eval(buf, n, jg_runtime_env(rt), out, &e) == JG_OK ? 0 : 1;
}

static int test_builtin_abs(void) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 98); e_imm(&b, -5);
    put8(&b, 0x0C); put16(&b, 0); put16(&b, 1);   /* call.builtin argc=1 */
    e_end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == 5);
    jg_runtime_destroy(rt);
    return 0;
}

static int test_builtin_minmax(void) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 135); e_imm(&b, 10); e_imm(&b, 3);
    put8(&b, 0x0C); put16(&b, 0); put16(&b, 2);
    e_end(&b);

    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == 3);                /* min(10,3) */
    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 90/91 param-block construction (S_067/S_069 create + type-5 path
   behavior). 90 = relative raw values; 91 = absolute uid references. */
static int test_builtin_90_91(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t b;

    /* builtin 90(handle, type=5, ctrl, end, max, rel=0) */
    memset(&b, 0, sizeof b);
    e_imm(&b, 90);
    e_imm(&b, h16(0x8B9F));            /* handle -> uid 0x166E */
    e_imm(&b, 5);
    e_imm(&b, 10); e_imm(&b, 20);          /* ctrl */
    e_imm(&b, 30); e_imm(&b, 40);          /* end */
    e_imm(&b, 6);                          /* max */
    e_imm(&b, 0);                          /* rel */
    e_call(&b, 8);
    e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    CHECK(jg_runtime_object_count(rt) == 1);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].behavior == 5);
    CHECK(o[0].px0 == 0 && o[0].py0 == 0);
    CHECK(o[0].px1 == 10 && o[0].py1 == 20);
    CHECK(o[0].px2 == 30 && o[0].py2 == 40);
    CHECK(o[0].path_max == 6);
    CHECK(!o[0].path_dynamic);

    /* re-run with rel=1 after moving the object: P1/P2 offset by P0 */
    o[0].x = 5; o[0].y = 7;
    memset(&b, 0, sizeof b);
    e_imm(&b, 90); e_imm(&b, h16(0x8B9F)); e_imm(&b, 5);
    e_imm(&b, 10); e_imm(&b, 20); e_imm(&b, 30); e_imm(&b, 40);
    e_imm(&b, 6); e_imm(&b, 1); e_call(&b, 8); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(o[0].px0 == 5 && o[0].py0 == 7);
    CHECK(o[0].px1 == 15 && o[0].py1 == 27);
    CHECK(o[0].px2 == 35 && o[0].py2 == 47);

    /* builtin 91: same block shape, but ctrl/end/max are uid handles. */
    jg_runtime_var_set(rt, 0x100, 12); jg_runtime_var_set(rt, 0x101, 22);
    jg_runtime_var_set(rt, 0x102, 32); jg_runtime_var_set(rt, 0x103, 42);
    jg_runtime_var_set(rt, 0x104, 6);
    memset(&b, 0, sizeof b);
    e_imm(&b, 91);
    e_imm(&b, h16(0x8C00));            /* handle -> uid 0x16CF */
    e_imm(&b, 5);
    e_imm(&b, (int16_t)(0x100 + 0x7531));
    e_imm(&b, (int16_t)(0x101 + 0x7531));
    e_imm(&b, (int16_t)(0x102 + 0x7531));
    e_imm(&b, (int16_t)(0x103 + 0x7531));
    e_imm(&b, (int16_t)(0x104 + 0x7531));
    e_imm(&b, 0);
    e_call(&b, 8);
    e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    CHECK(jg_runtime_object_count(rt) == 2);
    jg_object *p = jg_runtime_objects_mut(rt);
    CHECK(p[1].behavior == 5 && p[1].path_dynamic);
    CHECK(p[1].ux1 == 0x100 && p[1].uy1 == 0x101);
    CHECK(p[1].ux2 == 0x102 && p[1].uy2 == 0x103);
    CHECK(p[1].max_uid == 0x104);
    CHECK(p[1].path_rel == 0);

    jg_runtime_destroy(rt);
    return 0;
}

/* Object animation timers (S_036/S_041/S_040/S_059 + RT_035 arming). */
static int test_object_timers(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t b;

    /* create a type-5 path object: handle 0x8B9F -> uid 0x166E */
    memset(&b, 0, sizeof b);
    e_imm(&b, 90); e_imm(&b, h16(0x8B9F)); e_imm(&b, 5);
    e_imm(&b, 10); e_imm(&b, 20); e_imm(&b, 30); e_imm(&b, 40);
    e_imm(&b, 6); e_imm(&b, 0); e_call(&b, 8); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_object_count(rt) == 1);

    /* RT_035: S_041(interval_b=100) then S_036(interval_a=50) at now=1000. */
    jg_object *o = jg_runtime_arm_timers(rt, 0x166E, 50, 100, 1000);
    CHECK(o != NULL);
    CHECK(o->interval_b == 100 && o->interval_a == 50);
    CHECK(o->due_b == 1100 && o->due_a == 1050);

    /* S_059/S_040 set the due times directly. */
    jg_object_set_due_b(o, 2222);
    jg_object_set_due_a(o, 1111);
    CHECK(o->due_b == 2222 && o->due_a == 1111);

    jg_runtime_destroy(rt);
    return 0;
}

/* Builtin 90/91's record constructors. Kinds 1/9/16/21 are built as records in
   the object's behaviour array (FUN_1000_52c6 -> 5d06); builtin 90 rewinds the
   array first (FUN_1000_5324), so it replaces. Types whose constructor is not
   ported yet (5, 8, ...) still feed the decoded field model. */
static int test_builtin_behavior_types(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t b;
    jg_object *o;

    /* type 8 (S_025 stop/hide) is still field-modelled: 90(handle, 8) hides. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 90); e_imm(&b, h16(0x8B9F)); e_imm(&b, 8);
    e_call(&b, 2); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_object_count(rt) == 1);
    o = jg_runtime_objects_mut(rt);
    CHECK(o[0].behavior == 8);
    CHECK(o[0].visible == false);

    /* type 9 relative (90): the constructor writes the runtime fields itself
       (+0x0A start, +0x0E target, +0x14 speed) and FUN_1000_5c90 ticks it
       once, so t is already 1. Without arg5 the +4 byte is 0: no 44e8. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 90); e_imm(&b, h16(0x8C00)); e_imm(&b, 9);
    e_imm(&b, 10); e_imm(&b, 20); e_imm(&b, 30);
    e_call(&b, 5); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    jg_object *p = jg_runtime_objects_mut(rt);
    CHECK(p[1].behavior == 0);                  /* the record owns it */
    CHECK(p[1].beh_owned && p[1].beh_data != NULL);
    CHECK(p[1].beh_kind == 9 && p[1].beh_cursor == 1);
    CHECK(rd16_at(p[1].beh_data, 0x0A) == 0 && rd16_at(p[1].beh_data, 0x0C) == 0);
    CHECK(rd16_at(p[1].beh_data, 0x0E) == 10 && rd16_at(p[1].beh_data, 0x10) == 20);
    CHECK(rd16_at(p[1].beh_data, 0x12) == 1);   /* 5c90 ticked once */
    CHECK(rd16_at(p[1].beh_data, 0x14) == 30);  /* steps (= speed here) */

    /* type 21 (91): a 14-byte record {21, script uid, argc, params}, each word
       encoded with -0x7531 so the host path resolves the *value*. Args are
       (handle, 21, 559, 7) -> one parameter, value 7. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 91); e_imm(&b, h16(0x8D00)); e_imm(&b, 21);
    e_imm(&b, 0x22F);                     /* 559 */
    e_imm(&b, 7);
    e_call(&b, 4); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    jg_object *q = jg_runtime_objects_mut(rt);
    CHECK(q[2].behavior == 0 && q[2].beh_kind == 21);
    CHECK(q[2].beh_size == 14);
    CHECK(rd16_at(q[2].beh_data, 2) == ENCW(0x22F));
    CHECK(rd16_at(q[2].beh_data, 4) == 1);          /* one parameter */
    CHECK(rd16_at(q[2].beh_data, 6) == ENCW(7));

    /* type 1 relative (90): raw endpoints + 6364's |last-first|+1 in +6, then
       one 5c90 tick (which decrements the count to 3 and parks frame at 2). */
    memset(&b, 0, sizeof b);
    e_imm(&b, 90); e_imm(&b, h16(0x8E00)); e_imm(&b, 1);
    e_imm(&b, 2); e_imm(&b, 5); e_imm(&b, 0x100);
    e_call(&b, 5); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    jg_object *r = jg_runtime_objects_mut(rt);
    CHECK(r[3].behavior == 0 && r[3].beh_kind == 1);
    CHECK(rd16_at(r[3].beh_data, 2) == 2 && rd16_at(r[3].beh_data, 4) == 5);
    CHECK(rd16_at(r[3].beh_data, 8) == 0x100);
    CHECK(rd16_at(r[3].beh_data, 6) == 3);          /* 4 - the 5c90 tick */
    CHECK(r[3].frame == 3);                         /* 6364 parks on `first`, then the tick steps */

    /* 35cc: the interval is resolved from +8 on every fire, the count
       decrements and the window steps (wrapping at `last`). */
    jg_runtime_var_set(rt, 0x100, 50);
    (void)jg_runtime_behaviour_tick(rt, 50);   /* the return counts anchor
                                                  moves, and this object holds
                                                  a kind-9 record too */
    CHECK(rd16_at(r[3].beh_data, 6) == 2);
    CHECK(r[3].frame == 4);
    CHECK(r[3].due_a == 100);                       /* now + interval */

    /* type 1 absolute (91): the words are uid references and the enter body
       resolves them; with no variables set the window is [0,0], count 1. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 91); e_imm(&b, h16(0x8F00)); e_imm(&b, 1);
    e_imm(&b, (int16_t)(0x102 + 0x7531));
    e_imm(&b, (int16_t)(0x106 + 0x7531));
    e_imm(&b, (int16_t)(0x100 + 0x7531));
    e_call(&b, 5); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    jg_object *s_ = jg_runtime_objects_mut(rt);
    CHECK(s_[4].behavior == 0 && s_[4].beh_kind == 1);
    CHECK(rd16_at(s_[4].beh_data, 6) == 1);         /* the enter body's 6364 */

    jg_runtime_destroy(rt);
    return 0;
}

/* Script 113's card page on JUNGBUGD (findings/bugdrop_intro_timeline.md
   section 10): four builtin-91 calls append records for ONE object, so the
   pose records and the host callback coexist:

     91(109, 1, 0, 0, 0)         frame window [0,0], done at once
     91(109, 16, 41)             S_041 -> timer B = 41 ms per step
     91(109, 9, 0, -43, 32, 1, 0) linear move, speed 32 -> 13 steps
     91(109, 21, 96, 0)          callback into script 96, param 0

   The paper starts rolled up at y = -437 and must reach y = -43, then the
   callback fires every frame. Before the append model only the last record
   survived and the paper stayed at -437. */
static int test_bugdrop_card_records(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.call_script = record_script_calls;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    g_call_n = 0;
    int32_t out = 0;
    jg_object *o = jg_runtime_object_create(rt, 0x6D, 0x6D, 15);  /* handle 109 */
    CHECK(o != NULL);
    o->x = 0;
    o->y = -437;                     /* the rolled-up paper */
    buf_t b;

    memset(&b, 0, sizeof b);         /* 91(109, 1, 0, 0, 0) */
    e_imm(&b, 91); e_imm(&b, 0x6D); e_imm(&b, 1);
    e_imm(&b, 0); e_imm(&b, 0); e_imm(&b, 0);
    e_call(&b, 5); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    memset(&b, 0, sizeof b);         /* 91(109, 16, 41) */
    e_imm(&b, 91); e_imm(&b, 0x6D); e_imm(&b, 16); e_imm(&b, 41);
    e_call(&b, 3); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    memset(&b, 0, sizeof b);         /* 91(109, 9, 0, -43, 32, 1, 0) */
    e_imm(&b, 91); e_imm(&b, 0x6D); e_imm(&b, 9);
    e_imm(&b, 0); e_imm(&b, -43); e_imm(&b, 32); e_imm(&b, 1); e_imm(&b, 0);
    e_call(&b, 7); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    memset(&b, 0, sizeof b);         /* 91(109, 21, 96, 0) */
    e_imm(&b, 91); e_imm(&b, 0x6D); e_imm(&b, 21); e_imm(&b, 96); e_imm(&b, 0);
    e_call(&b, 4); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    /* All four records coexist: 10 + 6 + 22 + 14 bytes. */
    CHECK(o->beh_size == 52);
    CHECK(o->beh_kind == 1);         /* the walk stopped on the first record */
    CHECK(o->beh_cursor == 1);
    CHECK(o->y == -437);

    uint32_t now = 0;
    for (int i = 0; i < 400 && o->beh_data; i++) {
        jg_runtime_behaviour_tick(rt, now);
        now += 20;
    }
    /* ceil(394/32) = 13 steps -> exactly on the target, then kind 21. */
    CHECK(o->y == -43);
    CHECK(o->beh_kind == 21);
    CHECK(g_call_n >= 1 && g_calls[0] == 96);
    CHECK(o->beh_data != NULL);      /* kind 21 stays on the record */
    jg_runtime_destroy(rt);
    return 0;
}

/* Builtins 95/101/102: type-15 object lifecycle (set-current/create/destroy),
   gated by the RESGETTYPE res_type hook. */
static int16_t res_type_cb(void *ctx, uint16_t uid) {
    (void)ctx;
    return uid == 0x166E ? 15 : -1;
}

static int test_builtin_type15_lifecycle(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = res_type_cb;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t b;

    /* 101(handle 0x8B9F) -> create type-15 object, returns the handle. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 101); e_imm(&b, h16(0x8B9F)); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == h16(0x8B9F));
    CHECK(jg_runtime_object_count(rt) == 1);
    jg_object *o = jg_runtime_objects_mut(rt);
    CHECK(o[0].uid == 0x166E && o[0].handle == 0x8B9F);
    CHECK(o[0].res1_type == 15);

    /* 95(handle) -> set current-object global 0x14DC = uid, return 1. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 95); e_imm(&b, h16(0x8B9F)); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == 1);
    CHECK(jg_runtime_global_get(rt, 0x14DC) == 0x166E);

    /* 95 on a uid whose resource is not type 15 returns 0. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 95); e_imm(&b, (int16_t)(0x200 + 0x7531)); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == 0);

    /* 102(handle) -> destroy: hidden + dead. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 102); e_imm(&b, h16(0x8B9F)); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out == 1);
    CHECK(o[0].visible == false && o[0].alive == false);

    jg_runtime_destroy(rt);
    return 0;
}

/* Math builtins (49/65/66/126/128/133) over the JUNGU01 fixed-point
   conventions: angles in degrees*10, cos/sin result *10000. */
static int test_builtin_math(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t b;

    /* cos: 0 deg -> 10000, 90 deg -> 0, 180 deg -> -10000. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 65); e_imm(&b, 0); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out >= 9999 && out <= 10001);

    memset(&b, 0, sizeof b);
    e_imm(&b, 65); e_imm(&b, 900); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out >= -1 && out <= 1);

    memset(&b, 0, sizeof b);
    e_imm(&b, 65); e_imm(&b, 1800); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out >= -10001 && out <= -9999);

    /* sin: 90 deg -> 10000, 0 deg -> 0. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 66); e_imm(&b, 900); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(out >= 9999 && out <= 10001);

    /* sqrt: 100 -> 10, 0 -> 0. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 128); e_imm(&b, 100); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 10);

    /* distance: (0,0)-(3,4) -> 5. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 126); e_imm(&b, 0); e_imm(&b, 0); e_imm(&b, 3); e_imm(&b, 4);
    e_call(&b, 4); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 5);

    /* angle: (0,0)-(1,0) -> 0 deg; (0,0)-(0,1) -> 90 deg (900). */
    memset(&b, 0, sizeof b);
    e_imm(&b, 49); e_imm(&b, 0); e_imm(&b, 0); e_imm(&b, 1); e_imm(&b, 0);
    e_call(&b, 4); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 0);

    memset(&b, 0, sizeof b);
    e_imm(&b, 49); e_imm(&b, 0); e_imm(&b, 0); e_imm(&b, 0); e_imm(&b, 1);
    e_call(&b, 4); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 900);

    /* quadrant: raw-angle buckets 0/1/2/3. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 133); e_imm(&b, 0); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 0);
    memset(&b, 0, sizeof b);
    e_imm(&b, 133); e_imm(&b, 900); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 1);
    memset(&b, 0, sizeof b);
    e_imm(&b, 133); e_imm(&b, 1800); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 2);
    memset(&b, 0, sizeof b);
    e_imm(&b, 133); e_imm(&b, 2700); e_call(&b, 1); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 3);

    /* reflect: 2*normal - angle, normalized to [0, 3600). */
    memset(&b, 0, sizeof b);
    e_imm(&b, 127); e_imm(&b, 100); e_imm(&b, 500); e_call(&b, 2); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 900);

    memset(&b, 0, sizeof b);
    e_imm(&b, 127); e_imm(&b, 1000); e_imm(&b, 2000); e_call(&b, 2); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 3000);

    /* negative wraps: 2*100 - 3500 = -3300 -> 300. */
    memset(&b, 0, sizeof b);
    e_imm(&b, 127); e_imm(&b, 3500); e_imm(&b, 100); e_call(&b, 2); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0); CHECK(out == 300);

    jg_runtime_destroy(rt);
    return 0;
}

/* Fixed-point x10000 pair builtins 121/122/123 (JUNGLE.EXE 1008:1584 /
   1008:161e / 1008:1696). Args are (a, b, &pi, &pf); pi/pf point at the
   word pair holding the 10000-scaled {int, frac} value, addressed in uid
   space exactly as the expression VM's push.addr/idx.addr produce it. */
static int fixed_call(jg_runtime *rt, int32_t fn, int32_t a, int32_t b,
                      uint16_t pi, uint16_t pf) {
    buf_t bb; memset(&bb, 0, sizeof bb);
    e_imm(&bb, fn);
    e_imm(&bb, a);
    e_imm(&bb, b);
    e_addr(&bb, pi);
    e_addr(&bb, pf);
    put8(&bb, 0x0C); put16(&bb, 0); put16(&bb, 4);
    e_end(&bb);
    int32_t out = 0;
    return expr_eval(rt, bb.b, bb.n, &out);
}

static int test_builtin_fixed_point(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);

    /* 121 ADD: 1.5 + 0.7500 = 2.2500. */
    jg_runtime_var_set(rt, 0x200, 1);
    jg_runtime_var_set(rt, 0x201, 5000);
    CHECK(fixed_call(rt, 121, 0, 7500, 0x200, 0x201) == 0);
    CHECK(jg_runtime_var_get(rt, 0x200) == 2);
    CHECK(jg_runtime_var_get(rt, 0x201) == 2500);

    /* 121: -0.5000 + 0.7500 = 0.2500 (fraction carry across the sign). */
    jg_runtime_var_set(rt, 0x202, -1);
    jg_runtime_var_set(rt, 0x203, 5000);
    CHECK(fixed_call(rt, 121, 0, 7500, 0x202, 0x203) == 0);
    CHECK(jg_runtime_var_get(rt, 0x202) == 0);
    CHECK(jg_runtime_var_get(rt, 0x203) == 2500);

    /* 121: the a operand is an integer addend: 1.0 + 1 = 2.0. */
    jg_runtime_var_set(rt, 0x204, 1);
    jg_runtime_var_set(rt, 0x205, 0);
    CHECK(fixed_call(rt, 121, 1, 0, 0x204, 0x205) == 0);
    CHECK(jg_runtime_var_get(rt, 0x204) == 2);
    CHECK(jg_runtime_var_get(rt, 0x205) == 0);

    /* 122 MUL: Q *= (a*10000 + b). The b half is an integer multiplier in
       1/10000 units, so 1.5 (Q = 15000) * 0.5000 (A = 5000) gives
       t = 75,000,000 -> {7500, 0} (Q' = 7,500*10000). */
    jg_runtime_var_set(rt, 0x206, 1);
    jg_runtime_var_set(rt, 0x207, 5000);
    CHECK(fixed_call(rt, 122, 0, 5000, 0x206, 0x207) == 0);
    CHECK(jg_runtime_var_get(rt, 0x206) == 7500);
    CHECK(jg_runtime_var_get(rt, 0x207) == 0);

    /* 122: 2.0 * -0.5 (A = -5000) = -100,000,000 -> {-10000, 0}. */
    jg_runtime_var_set(rt, 0x208, 2);
    jg_runtime_var_set(rt, 0x209, 0);
    CHECK(fixed_call(rt, 122, -1, 5000, 0x208, 0x209) == 0);
    CHECK(jg_runtime_var_get(rt, 0x208) == -10000);
    CHECK(jg_runtime_var_get(rt, 0x209) == 0);

    /* 123 DIV: 3.0 / 10 = 0.3000 -- the shape every shipped call site uses
       (all 16 pass a == 0). */
    jg_runtime_var_set(rt, 0x20a, 3);
    jg_runtime_var_set(rt, 0x20b, 0);
    CHECK(fixed_call(rt, 123, 0, 10, 0x20a, 0x20b) == 0);
    CHECK(jg_runtime_var_get(rt, 0x20a) == 0);
    CHECK(jg_runtime_var_get(rt, 0x20b) == 3000);

    /* 123: a divisor of (1, 0) is the raw value 10000, i.e. divide by
       10000 -- faithful to the wrapper, which scales a by 10000. */
    jg_runtime_var_set(rt, 0x20c, 5);
    jg_runtime_var_set(rt, 0x20d, 0);
    CHECK(fixed_call(rt, 123, 1, 0, 0x20c, 0x20d) == 0);
    CHECK(jg_runtime_var_get(rt, 0x20c) == 0);
    CHECK(jg_runtime_var_get(rt, 0x20d) == 5);

    /* 123: -0.5000 / 10 truncates toward zero: 0, -500. */
    jg_runtime_var_set(rt, 0x20e, -1);
    jg_runtime_var_set(rt, 0x20f, 5000);
    CHECK(fixed_call(rt, 123, 0, 10, 0x20e, 0x20f) == 0);
    CHECK(jg_runtime_var_get(rt, 0x20e) == 0);
    CHECK(jg_runtime_var_get(rt, 0x20f) == -500);

    /* 123: divide by zero leaves the pair untouched (the original would
       trap on DIV; the engine must not crash). */
    jg_runtime_var_set(rt, 0x210, 7);
    jg_runtime_var_set(rt, 0x211, 25);
    CHECK(fixed_call(rt, 123, 0, 0, 0x210, 0x211) == 0);
    CHECK(jg_runtime_var_get(rt, 0x210) == 7);
    CHECK(jg_runtime_var_get(rt, 0x211) == 25);

    /* 123: divisor -1 negates (a == 0, b == -1). */
    jg_runtime_var_set(rt, 0x212, 2);
    jg_runtime_var_set(rt, 0x213, 2500);
    CHECK(fixed_call(rt, 123, 0, -1, 0x212, 0x213) == 0);
    CHECK(jg_runtime_var_get(rt, 0x212) == -2);
    CHECK(jg_runtime_var_get(rt, 0x213) == -2500);

    /* Fewer than four args is a no-op (the original pops unconditionally,
       but no shipped site passes anything else). */
    {
        buf_t bb; memset(&bb, 0, sizeof bb);
        e_imm(&bb, 121); e_imm(&bb, 0); e_call(&bb, 1); e_end(&bb);
        int32_t out = 0;
        CHECK(expr_eval(rt, bb.b, bb.n, &out) == 0);
    }

    jg_runtime_destroy(rt);
    return 0;
}

/* --- builtin 124 (COLLIDE) -------------------------------------------- */

/* JUNGU01 COLLIDE (ord 36, seg1 0x0ebc; wrapper JUNGLE.EXE 1008:16fe). The
   eight arguments are (x1, y1, x2, y2, &m1, &a1, &m2, &a2): the positions are
   script words, then four uid-space pointers as push.addr leaves them -- m is
   the speed (magnitude), a the heading in degrees*10. The table below is
   findings/collide.md section 8 verbatim; every value is exact. */
typedef struct {
    int32_t pos[4];               /* x1, y1, x2, y2 */
    int16_t in[4];                /* m1, a1, m2, a2 as stored */
    int16_t out[4];               /* expected after the call */
} collide_vec;

static const collide_vec collide_vectors[] = {
    /* V1 head-on: the speeds trade and both headings reverse. */
    {{100, 100, 200, 100}, {1000, 0, 1000, 1800}, {1000, 1800, 1000, 0}},
    /* V2 diagonal (base 450); 799 is sqrt(565^2 + 565^2) with
       565 = (800*7071)/10000 truncated. */
    {{0, 0, 100, 100}, {800, 0, 800, 1800}, {799, 2700, 799, 900}},
    /* V3 pure tangential pair: nothing changes. */
    {{100, 100, 200, 100}, {1000, 900, 500, 2700}, {1000, 900, 500, 2700}},
    /* V4 asymmetric: negative atan2 wraps to 337. */
    {{500, -300, 100, 100}, {1200, 600, 900, 2400}, {1181, 337, 922, 2053}},
    /* V5 only one magnitude is zero: it still runs (not the early-out). */
    {{100, 100, 200, 100}, {0, 0, 500, 0}, {500, 0, 0, 0}},
    /* V6 both magnitudes zero: early-out, nothing written. */
    {{100, 100, 200, 100}, {0, 0, 0, 0}, {0, 0, 0, 0}},
    /* V7 the y1 == 30000 sentinel as "set velocity": a no-op here. */
    {{900, 30000, 30000, 30000}, {40, 0, 40, 0}, {40, 0, 40, 0}},
    /* V8 sentinel with different headings: sqrt(50) = 7.07 -> 7. */
    {{1800, 30000, 30000, 30000}, {5, 2700, 5, 0}, {7, 3150, 0, 1800}},
    /* V9 sentinel with a raw base of 30000: 100 -> 99 proves the truncating
       fixed point. */
    {{30000, 30000, 30000, 30000}, {100, 1000, 100, 1000}, {99, 1000, 99, 1000}},
    /* V10 coincident points: base atan2(0,0) = 0, 32-bit path. */
    {{0, 0, 0, 0}, {1000, 1000, 20000, 2700}, {984, 900, 20000, 2696}},
};

static int32_t collide_call(jg_runtime *rt, const int32_t pos[4],
                            uint16_t aA, uint16_t aB, uint16_t aC,
                            uint16_t aD) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 124);
    e_imm(&b, pos[0]); e_imm(&b, pos[1]); e_imm(&b, pos[2]); e_imm(&b, pos[3]);
    e_addr(&b, aA); e_addr(&b, aB); e_addr(&b, aC); e_addr(&b, aD);
    e_call(&b, 8);
    e_end(&b);
    int32_t out = 0;
    if (expr_eval(rt, b.b, b.n, &out) != 0) return -1;   /* build error */
    return out;
}


/* Builtin 115 (S_075 -> FUN_1000_1754): one path step for each axis, written
   through the two pointer arguments. Script order is (outX, outY, y2, x2,
   y1, x1, y0, x0, max, frame) -- the points are interleaved (y,x). */
static int test_builtin_path_builtin(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    const uint16_t OX = 0x300, OY = 0x301;
    int32_t a[10];
    buf_t b;

    /* t = 0 picks the start point; t = max picks the end point. */
    a[0] = OX; a[1] = OY;
    a[2] = 66; a[3] = 33; a[4] = 55; a[5] = 22; a[6] = 44; a[7] = 11;
    a[8] = 1024; a[9] = 0;
    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 10; i++) e_imm(&b, a[i]);
    e_call(&b, 10); e_end(&b);
    int32_t out = -1;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == 11);     /* x0 */
    CHECK(jg_runtime_var_get(rt, OY) == 44);     /* y0 */
    CHECK(out == 11);                            /* AX = the x result */

    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 9; i++) e_imm(&b, a[i]);
    e_imm(&b, 1024);                             /* frame = max */
    e_call(&b, 10); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == 33);     /* x2 */
    CHECK(jg_runtime_var_get(rt, OY) == 66);     /* y2 */
    CHECK(out == 33);

    /* Midpoint of a linear path: both axes land on their control value. */
    a[2] = 200; a[3] = 200; a[4] = 100; a[5] = 100;
    a[6] = 0; a[7] = 0; a[8] = 1024; a[9] = 512;
    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 10; i++) e_imm(&b, a[i]);
    e_call(&b, 10); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == 100);
    CHECK(jg_runtime_var_get(rt, OY) == 100);
    CHECK(out == 100);

    /* max == 0: the engine's jg_sprite_path_step guards the original's
       divide-by-zero and returns the start point. */
    a[2] = 66; a[3] = 33; a[4] = 55; a[5] = 22; a[6] = 44; a[7] = 11;
    a[8] = 0; a[9] = 7;
    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 10; i++) e_imm(&b, a[i]);
    e_call(&b, 10); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == 11);     /* c0 */
    CHECK(jg_runtime_var_get(rt, OY) == 44);

    /* Half-way rounding: t = ((1*1024)+1)/3 = 341, c0=0, c1=1000, c2=0. */
    a[2] = 0; a[3] = 0; a[4] = 1000; a[5] = 1000; a[6] = 0; a[7] = 0;
    a[8] = 3; a[9] = 1;
    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 10; i++) e_imm(&b, a[i]);
    e_call(&b, 10); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == 888);
    CHECK(jg_runtime_var_get(rt, OY) == 888);

    /* Negative coordinates survive the word store (t = 0 -> c0). */
    a[2] = 100; a[3] = 100; a[4] = 0; a[5] = 0; a[6] = -100; a[7] = -100;
    a[8] = 1024; a[9] = 0;
    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 10; i++) e_imm(&b, a[i]);
    e_call(&b, 10); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == -100);
    CHECK(jg_runtime_var_get(rt, OY) == -100);

    /* Fewer than ten arguments writes nothing. */
    jg_runtime_var_set(rt, OX, 7);
    jg_runtime_var_set(rt, OY, 7);
    memset(&b, 0, sizeof b);
    e_imm(&b, 115);
    e_addr(&b, OX); e_addr(&b, OY);
    for (int i = 2; i < 9; i++) e_imm(&b, a[i]);
    e_call(&b, 9); e_end(&b);
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);
    CHECK(jg_runtime_var_get(rt, OX) == 7);
    CHECK(jg_runtime_var_get(rt, OY) == 7);

    jg_runtime_destroy(rt);
    return 0;
}


/* Kind 21 (the animation timeline): the per-frame tick stages the behaviour
   record and runs the script named by param 0 with param 1 in frame slot 0
   (FUN_1000_4b16 -> FUN_1000_43be -> host callback). The ctx+0xA7F latch
   keeps a nested tick from re-entering the callback. */
typedef struct {
    jg_runtime *rt;
    int calls, fn, argc, arg0, slot0;
    int depth;
} k21_log;

static void k21_script(void *ctx, uint16_t fn, const int32_t *args,
                       uint16_t argc) {
    k21_log *l = ctx;
    l->calls++;
    l->fn = fn;
    l->argc = argc;
    l->arg0 = argc ? args[0] : -1;
    l->slot0 = jg_runtime_var_get(l->rt, 0x13FE);
    if (l->depth++ == 0) jg_runtime_behaviour_tick(l->rt, 100);
}

static int test_builtin_type21(void) {
    k21_log log;
    memset(&log, 0, sizeof log);
    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = k21_script;
    ops.ctx = &log;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    log.rt = rt;

    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 91); e_imm(&b, 0x8D00); e_imm(&b, 21);
    e_imm(&b, 559); e_imm(&b, 1234);
    e_call(&b, 4); e_end(&b);
    int32_t out = 0;
    CHECK(expr_eval(rt, b.b, b.n, &out) == 0);

    CHECK(jg_runtime_behaviour_tick(rt, 50) == 0);   /* no object moved */
    CHECK(log.calls == 1);                           /* nested tick suppressed */
    CHECK(log.fn == 559 && log.argc == 1 && log.arg0 == 1234);
    CHECK(log.slot0 == 1234);                        /* step in frame slot 0 */

    CHECK(jg_runtime_behaviour_tick(rt, 66) == 0);
    CHECK(log.calls == 2);

    /* A hidden object does not fire. */
    jg_runtime_objects_mut(rt)[0].hidden = true;
    CHECK(jg_runtime_behaviour_tick(rt, 82) == 0);
    CHECK(log.calls == 2);

    jg_runtime_destroy(rt);
    return 0;
}


/* P3 key-action layer: FUN_1008_4fde bind, 4e6e key-down, 1008:4efc key-up,
   1008:4fae settle and 3fe4's per-player machine. The chord's state bytes
   are the shipped image's fixed direction codes (0x10/0x20/0x80/0x40 then
   0x01/0x02); 0x54 decodes the held-direction mask. */
static int test_input_action_layer(void) {
    call_log log;
    memset(&log, 0, sizeof log);
    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.call_script = mock_script;
    ops.ctx = &log;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    log.rt = rt;

    static const int32_t field[6] = { 3, 5, 7, 6, 1, 2 };
    static const int32_t vk[6] = { 0x46, 0x56, 0x43, 0x42, 0x31, 0x32 };
    for (int i = 0; i < 6; i++) {
        const int32_t a[3] = { 0, field[i], vk[i] };
        CHECK(builtin_n(rt, 107, a, 3) == 0);
    }

    /* Nothing is bound until 4fde runs. */
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 1);
    jg_runtime_input_bind(rt, 1, 0);

    /* Up (state 0x10 -> bit 1 -> code 3). */
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 0);
    CHECK(jg_runtime_input_state(rt, 0) == 3);
    CHECK(jg_runtime_input_history(rt, 0) == 3);
    /* The latch is one-shot until a release re-arms it. */
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 1);
    /* Up+Down = mask 3 -> 0x88, suppressed: the current code stays. */
    CHECK(jg_runtime_input_key_down(rt, 0x56) == 0);
    CHECK(jg_runtime_input_state(rt, 0) == 3);
    /* Button 1 (state 0x01) is not a direction: it ORs the button mask. */
    CHECK(jg_runtime_input_key_down(rt, 0x31) == 0);
    CHECK(jg_runtime_input_buttons(rt, 0) == 1);
    /* The original accepts 0x100 and writes into the device block; rejected. */
    CHECK(jg_runtime_input_key_down(rt, 0x100) == 1);

    /* Releases re-arm and clear; the last one (mask 0 -> code 0) fires. */
    CHECK(jg_runtime_input_key_up(rt, 0x42) == 0);
    CHECK(jg_runtime_input_key_up(rt, 0x56) == 0);   /* mask 1 -> code 3 */
    CHECK(jg_runtime_input_key_up(rt, 0x46) == 0);   /* mask 0 -> settle */
    jg_runtime_input_tick(rt, 200);
    CHECK(jg_runtime_input_state(rt, 0) == 0);

    /* Unbind sweeps every entry of that action and arms nothing. */
    jg_runtime_input_bind(rt, 0, 0);
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 1);

    /* Change script: FUN_1008_3fe4 posts (player uid, code uid) to it. */
    jg_runtime_input_bind(rt, 1, 0);
    jg_runtime_input_set_script(rt, 0, 559);
    CHECK(jg_runtime_input_key_down(rt, 0x46) == 0);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(log.fn == 559 && log.argc == 2);
    CHECK(log.arg0 == 0 && log.arg1 == 3);   /* player 0, code 3 */

    /* Owner map: 0x48CB[action+1] selects the player block. */
    jg_runtime_input_set_owner(rt, 1, 1);
    jg_runtime_input_set_script(rt, 1, 570);
    CHECK(jg_runtime_input_key_up(rt, 0x46) == 0);
    CHECK(jg_runtime_input_key_down(rt, 0x56) == 0);
    CHECK(jg_runtime_input_state(rt, 1) == 5);
    CHECK(jg_runtime_event_dispatch(rt) >= 1);

    jg_runtime_destroy(rt);
    return 0;
}

static int test_builtin_collide(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    const uint16_t A = 0x300, B = 0x301, C = 0x302, D = 0x303;

    for (size_t i = 0; i < sizeof collide_vectors / sizeof collide_vectors[0];
         i++) {
        const collide_vec *v = &collide_vectors[i];
        jg_runtime_var_set(rt, A, v->in[0]);
        jg_runtime_var_set(rt, B, v->in[1]);
        jg_runtime_var_set(rt, C, v->in[2]);
        jg_runtime_var_set(rt, D, v->in[3]);
        CHECK(collide_call(rt, v->pos, A, B, C, D) == v->out[3]);
        CHECK((int16_t)jg_runtime_var_get(rt, A) == v->out[0]);   /* speed 1 */
        CHECK((int16_t)jg_runtime_var_get(rt, B) == v->out[1]);   /* angle 1 */
        CHECK((int16_t)jg_runtime_var_get(rt, C) == v->out[2]);   /* speed 2 */
        CHECK((int16_t)jg_runtime_var_get(rt, D) == v->out[3]);   /* angle 2 */
    }

    /* The early-out is *m1 == 0 AND *m2 == 0, and it writes nothing. A
       non-zero base angle makes it visible: a buggy port that ran the body
       would set both headings to the base (450 for this pair). */
    {
        const int32_t pos[4] = {0, 0, 100, 100};
        jg_runtime_var_set(rt, A, 0); jg_runtime_var_set(rt, B, 0);
        jg_runtime_var_set(rt, C, 0); jg_runtime_var_set(rt, D, 0);
        CHECK(collide_call(rt, pos, A, B, C, D) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 0);
        CHECK(jg_runtime_var_get(rt, B) == 0);
        CHECK(jg_runtime_var_get(rt, C) == 0);
        CHECK(jg_runtime_var_get(rt, D) == 0);
    }

    /* Aliased magnitudes (aA == aC, five shipped sites): both components are
       read from the one cell, then the store order makes *m2 win. Body 1
       alone would be sqrt(1000^2 + 1000^2) = 1414; the cell must hold 0. */
    {
        const int32_t pos[4] = {0, 0, 100, 0};      /* base 0 */
        jg_runtime_var_set(rt, A, 1000);            /* m1 == m2 */
        jg_runtime_var_set(rt, B, 900);             /* a1: along +y */
        jg_runtime_var_set(rt, D, 0);               /* a2: along +x */
        CHECK(collide_call(rt, pos, A, B, A, D) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 0);      /* *m2, written last */
        CHECK(jg_runtime_var_get(rt, B) == 450);    /* atan2(1000,1000) */
        CHECK(jg_runtime_var_get(rt, D) == 0);
    }

    /* Aliased headings (aB == aD): the field is decremented in place and then
       read, so the base is subtracted twice (450 -> -450). A port that
       subtracted once would leave 1000/450 here, not 999/0. */
    {
        const int32_t pos[4] = {0, 0, 100, 100};    /* base 450 */
        jg_runtime_var_set(rt, A, 1000);
        jg_runtime_var_set(rt, B, 450);
        jg_runtime_var_set(rt, C, 1000);
        CHECK(collide_call(rt, pos, A, B, C, B) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 999);    /* 707^2 + 707^2 -> 999 */
        CHECK(jg_runtime_var_get(rt, C) == 999);
        CHECK(jg_runtime_var_get(rt, B) == 0);      /* 450 + atan2(-707,707) */
    }

    /* Negative speed and angle: the angle fields wrap in place and the
       magnitudes are signed (imulw). base = 900 for a straight +y pair. */
    {
        const int32_t pos[4] = {0, 0, 0, 100};
        jg_runtime_var_set(rt, A, -1000);
        jg_runtime_var_set(rt, B, -900);            /* -> -1800: cos -1, sin 0 */
        jg_runtime_var_set(rt, C, -800);
        jg_runtime_var_set(rt, D, 900);             /* -> 0 */
        CHECK(collide_call(rt, pos, A, B, C, D) == 900);
        CHECK(jg_runtime_var_get(rt, A) == 800);
        CHECK(jg_runtime_var_get(rt, B) == 2700);
        CHECK(jg_runtime_var_get(rt, C) == 1000);
        CHECK(jg_runtime_var_get(rt, D) == 900);
    }

    /* The wrapper pushes 16-bit words, so the four scalar arguments are
       truncated to a word -- drive the callback directly to hand it values
       outside that range. Same problem as V1, so the same results. */
    {
        int32_t wide[8];
        jg_runtime_var_set(rt, A, 1000); jg_runtime_var_set(rt, B, 0);
        jg_runtime_var_set(rt, C, 1000); jg_runtime_var_set(rt, D, 1800);
        wide[0] = 100 + 0x10000;                    /* -> 100 */
        wide[1] = 100 - 0x10000;                    /* -> 100 */
        wide[2] = 200 + 0x20000;                    /* -> 200 */
        wide[3] = 100 + 0x30000;                    /* -> 100 */
        wide[4] = A; wide[5] = B; wide[6] = C; wide[7] = D;
        const jg_expr_env *env = jg_runtime_env(rt);
        CHECK(env->call_builtin(env->ctx, 124, wide, 8) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 1000);
        CHECK(jg_runtime_var_get(rt, B) == 1800);
        CHECK(jg_runtime_var_get(rt, C) == 1000);
        CHECK(jg_runtime_var_get(rt, D) == 0);

        /* Fewer than eight arguments is a no-op (the original pops 8 words
           unconditionally; no shipped site passes anything else). */
        jg_runtime_var_set(rt, A, 7); jg_runtime_var_set(rt, B, 7);
        jg_runtime_var_set(rt, C, 7); jg_runtime_var_set(rt, D, 7);
        CHECK(env->call_builtin(env->ctx, 124, wide, 7) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 7);
        CHECK(jg_runtime_var_get(rt, B) == 7);
        CHECK(jg_runtime_var_get(rt, C) == 7);
        CHECK(jg_runtime_var_get(rt, D) == 7);
    }

    /* The 32-bit sum goes negative: cC = +32768, sA = -32768 makes
       cC^2 + sA^2 == 0x80000000. FSQRT of the negative value is invalid and
       FISTPL stores 0x80000000, whose low word is 0; a port that took the
       sum as a C int32 would instead produce 46341 -> 46341 & 0xFFFF. */
    {
        const int32_t pos[4] = {0, 30000, 0, 0};    /* sentinel: base = x1 = 0 */
        jg_runtime_var_set(rt, A, -32768);
        jg_runtime_var_set(rt, B, 900);             /* sin = 10000 */
        jg_runtime_var_set(rt, C, -32768);
        jg_runtime_var_set(rt, D, 1800);            /* cos = -10000 */
        CHECK(collide_call(rt, pos, A, B, C, D) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 0);
        CHECK(jg_runtime_var_get(rt, B) == 3150);
        CHECK(jg_runtime_var_get(rt, C) == 0);
        CHECK(jg_runtime_var_get(rt, D) == 0);
    }

    /* 16-bit wrapping deltas: x2-x1 = 32767-(-32768) wraps to -1, so the
       base is atan2(0,-1) = 1800. A 32-bit delta would give base 0 and a
       different angle pair (450/1350 instead of 1350/450). */
    {
        const int32_t pos[4] = { -32768, 0, 32767, 0 };
        jg_runtime_var_set(rt, A, 1000);
        jg_runtime_var_set(rt, B, 450);
        jg_runtime_var_set(rt, C, 1000);
        jg_runtime_var_set(rt, D, 1350);
        CHECK(collide_call(rt, pos, A, B, C, D) == 450);
        CHECK(jg_runtime_var_get(rt, A) == 999);
        CHECK(jg_runtime_var_get(rt, B) == 1350);
        CHECK(jg_runtime_var_get(rt, C) == 999);
        CHECK(jg_runtime_var_get(rt, D) == 450);
    }

    /* Sentinel with an unnormalised base near the int16 limit: base x1 =
       32767, and the rewrite adds the base with a 16-bit wrap (0x103D/0x1063)
       before normalising. Without the wrap this vector yields different
       angles (a spec-inherited edge, fixed in the port). */
    {
        const int32_t pos[4] = { 32767, 30000, 0, 0 };
        jg_runtime_var_set(rt, A, 1000);
        jg_runtime_var_set(rt, B, 450);
        jg_runtime_var_set(rt, C, 1000);
        jg_runtime_var_set(rt, D, 900);
        CHECK(collide_call(rt, pos, A, B, C, D) == 21);
        CHECK(jg_runtime_var_get(rt, A) == 614);
        CHECK(jg_runtime_var_get(rt, B) == 3366);
        CHECK(jg_runtime_var_get(rt, C) == 1272);
        CHECK(jg_runtime_var_get(rt, D) == 21);
    }

    /* Aliased magnitude/heading (aA == aB): the heading decrement writes the
       shared cell before the magnitude is read, so m1 becomes 1000-900. The
       later heading store overwrites *m1, leaving the new angle there. */
    {
        const int32_t pos[4] = { 900, 30000, 0, 0 };   /* base = x1 = 900 */
        jg_runtime_var_set(rt, A, 1000);               /* m1 == a1 */
        jg_runtime_var_set(rt, C, 1000);
        jg_runtime_var_set(rt, D, 500);
        CHECK(collide_call(rt, pos, A, A, C, D) == 87);
        CHECK(jg_runtime_var_get(rt, A) == 912);       /* last store: ang1 */
        CHECK(jg_runtime_var_get(rt, C) == 649);
        CHECK(jg_runtime_var_get(rt, D) == 87);
    }

    /* Four-digit pi pinning, three ways.
       (a) Table: T[106] = 1839 under floor(10000*sin(i*3.1415/1800)+0.5) but
           1840 under exact pi, so the first magnitude is 2093 (2094 with
           M_PI).
       (b) atan2 scale: atan2(sin 57, 1000) truncates to 448 with 3.1415 and
           447 with exact pi.
       (c) atan2 scale again through a wrapping-ish pair: (-200,-182) gives
           magnitudes 9999 with 3.1415 and 10000 with exact pi. */
    {
        const int32_t pos[4] = { 0, 30000, 0, 0 };     /* base 0 */
        jg_runtime_var_set(rt, A, 10000);
        jg_runtime_var_set(rt, B, 106);
        jg_runtime_var_set(rt, C, 1000);
        jg_runtime_var_set(rt, D, 0);
        CHECK(collide_call(rt, pos, A, B, C, D) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 2093);
        CHECK(jg_runtime_var_get(rt, B) == 614);
        CHECK(jg_runtime_var_get(rt, C) == 9829);
        CHECK(jg_runtime_var_get(rt, D) == 0);
    }
    {
        const int32_t pos[4] = { 0, 30000, 0, 0 };
        jg_runtime_var_set(rt, A, 10000);
        jg_runtime_var_set(rt, B, 57);
        jg_runtime_var_set(rt, C, 1000);
        jg_runtime_var_set(rt, D, 0);
        CHECK(collide_call(rt, pos, A, B, C, D) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 1409);
        CHECK(jg_runtime_var_get(rt, B) == 448);
        CHECK(jg_runtime_var_get(rt, C) == 9951);
        CHECK(jg_runtime_var_get(rt, D) == 0);
    }
    {
        const int32_t pos[4] = { 0, 0, -200, -182 };
        jg_runtime_var_set(rt, A, 10000);
        jg_runtime_var_set(rt, B, 0);
        jg_runtime_var_set(rt, C, 10000);
        jg_runtime_var_set(rt, D, 0);
        CHECK(collide_call(rt, pos, A, B, C, D) == 0);
        CHECK(jg_runtime_var_get(rt, A) == 9999);
        CHECK(jg_runtime_var_get(rt, B) == 0);
        CHECK(jg_runtime_var_get(rt, C) == 9999);
        CHECK(jg_runtime_var_get(rt, D) == 0);
    }

    jg_runtime_destroy(rt);
    return 0;
}

/* --- builtin 57 (strcmp) ---------------------------------------------- */

/* 1008:0c52 -> USER.430 LSTRCMP. The arrays below are the verbatim RPN of
   shipped records (findings/string_builtin.md section 2); the pool text is
   synthetic because no shipped container stores it (section 3.3). */

/* JUNGBUGD res0133 +0x1d3 (the same record in BURP/HIPP/PINB/SHOT; JUNGSCOR
   pushes 9/10 instead of 8/9): IF strcmp(8,9) < 0. Pool handle 8 = slot 7. */
static const uint8_t strcmp_lt[] = {
    0x01, 0x39, 0x00,                    /* push 57 */
    0x01, 0x08, 0x00, 0x01, 0x09, 0x00,  /* push 8, push 9 */
    0x0C, 0x04, 0x00, 0x02, 0x00,        /* call.builtin argc=2 */
    0x01, 0x00, 0x00, 0x18,              /* push 0, lt */
    0x00
};

/* JUNGBUGD res0418 +0x85: IF strcmp(11, 0x803E) != 0. Handle 11 = slot 10;
   0x803E is the resource-string namespace (bit 15). */
static const uint8_t strcmp_ne[] = {
    0x01, 0x39, 0x00,
    0x01, 0x0B, 0x00, 0x01, 0x3E, 0x80,
    0x0C, 0x02, 0x00, 0x02, 0x00,
    0x01, 0x00, 0x00, 0x1B,              /* push 0, ne */
    0x00
};

/* JUNGBUGD res0424 +0x88: v13ff = strcmp(11, 0x803E) -- the STMT form, which
   keeps the raw comparison result. */
static const uint8_t strcmp_store[] = {
    0x04, 0xFF, 0x13,                    /* push.addr v13ff */
    0x01, 0x39, 0x00,
    0x01, 0x0B, 0x00, 0x01, 0x3E, 0x80,
    0x0C, 0x02, 0x00, 0x02, 0x00,
    0x08,                                /* store */
    0x00
};

/* ops.string_get stub for the resource-string namespace: answers one bit-15
   handle. */
typedef struct { uint16_t handle; const char *text; } res_string;
static bool res_string_get(void *ctx, uint16_t handle, const char **out) {
    const res_string *rs = ctx;
    if (handle != rs->handle) return false;
    *out = rs->text;
    return true;
}
static bool res_string_decline(void *ctx, uint16_t handle, const char **out) {
    (void)ctx; (void)handle; (void)out;
    return false;
}
static bool res_string_null(void *ctx, uint16_t handle, const char **out) {
    (void)ctx; (void)handle;
    *out = NULL;
    return true;
}

/* Bare strcmp(a,b) through the expression environment; the callers check only
   the sign (the magnitude is a documented engine divergence, section 6 R3). */
static int strcmp_of(jg_runtime *rt, int32_t ha, int32_t hb, int32_t *out) {
    buf_t b; memset(&b, 0, sizeof b);
    e_imm(&b, 57); e_imm(&b, ha); e_imm(&b, hb);
    e_call(&b, 2); e_end(&b);
    return expr_eval(rt, b.b, b.n, out);
}

static int test_builtin_strcmp(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);
    int32_t out = 0;

    /* Group A: "abc" vs "abd" takes the shipped arm (strcmp < 0). */
    jg_runtime_string_set(rt, 7, "abc");
    jg_runtime_string_set(rt, 8, "abd");
    CHECK(expr_eval(rt, strcmp_lt, sizeof strcmp_lt, &out) == 0);
    CHECK(out == 1);

    jg_runtime_string_set(rt, 8, "abc");
    CHECK(expr_eval(rt, strcmp_lt, sizeof strcmp_lt, &out) == 0);
    CHECK(out == 0);                       /* equal -> else arm */

    jg_runtime_string_set(rt, 7, "ab");
    jg_runtime_string_set(rt, 8, "abc");
    CHECK(strcmp_of(rt, 8, 9, &out) == 0);
    CHECK(out == -99);                     /* raw LSTRCMP: '\0' - 'c' */

    /* Case sensitivity: 57 is LSTRCMP, 58 is LSTRCMPI. */
    jg_runtime_string_set(rt, 7, "abc");
    jg_runtime_string_set(rt, 8, "ABC");
    CHECK(strcmp_of(rt, 8, 9, &out) == 0);
    CHECK(out == 32);                      /* raw: 'a' - 'A', unsigned */

    /* Handle 0 is the null string: it compares as "" and never faults. */
    CHECK(strcmp_of(rt, 0, 8, &out) == 0);
    CHECK(out < 0);
    CHECK(strcmp_of(rt, 0, 0, &out) == 0);
    CHECK(out == 0);

    /* Group B: a pool handle against the resource-string namespace. */
    res_string rs = { 0x803E, "y" };
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.string_get = res_string_get;
    ops.ctx = &rs;
    jg_runtime_destroy(rt);
    rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);

    jg_runtime_string_set(rt, 10, "x");
    CHECK(expr_eval(rt, strcmp_ne, sizeof strcmp_ne, &out) == 0);
    CHECK(out == 1);                       /* "x" != "y" */
    rs.text = "x";
    CHECK(expr_eval(rt, strcmp_ne, sizeof strcmp_ne, &out) == 0);
    CHECK(out == 0);                       /* "x" == "x" -> else arm */

    /* The STMT form stores the sign in v13ff for the following IF. */
    jg_runtime_string_set(rt, 10, "abc");
    rs.text = "abd";
    CHECK(expr_eval(rt, strcmp_store, sizeof strcmp_store, &out) == 0);
    CHECK(jg_runtime_var_get(rt, 0x13FF) < 0);
    rs.text = "abc";
    CHECK(expr_eval(rt, strcmp_store, sizeof strcmp_store, &out) == 0);
    CHECK(jg_runtime_var_get(rt, 0x13FF) == 0);

    /* A hook that declines, or answers with no text, resolves to "". */
    memset(&ops, 0, sizeof ops);
    ops.string_get = res_string_decline;
    jg_runtime_destroy(rt);
    rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    CHECK(jg_runtime_string_resolve(rt, 0x803E)[0] == '\0');
    memset(&ops, 0, sizeof ops);
    ops.string_get = res_string_null;
    jg_runtime_destroy(rt);
    rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    CHECK(jg_runtime_string_resolve(rt, 0x803E)[0] == '\0');

    /* argc < 2 yields 0 without touching the pool. */
    buf_t few; memset(&few, 0, sizeof few);
    e_imm(&few, 57); e_imm(&few, 8); e_call(&few, 1); e_end(&few);
    CHECK(expr_eval(rt, few.b, few.n, &out) == 0);
    CHECK(out == 0);

    jg_runtime_destroy(rt);
    return 0;
}

static int test_strcmp_pool_bounds(void) {
    jg_runtime *rt = jg_runtime_create(NULL);
    CHECK(rt != NULL);

    /* Capacity: an index past JG_STRING_SLOTS is ignored, not written. */
    jg_runtime_string_set(rt, 200, "x");
    CHECK(jg_runtime_string_get(rt, 200)[0] == '\0');
    CHECK(jg_runtime_string_resolve(rt, (uint16_t)201)[0] == '\0');

    /* Truncation: 127 chars + NUL, the setchar builtin's 0x7F bound. */
    char long_s[JG_STRING_SLOT_SIZE + 8];
    memset(long_s, 'a', sizeof long_s - 1);
    long_s[sizeof long_s - 1] = '\0';
    jg_runtime_string_set(rt, 0, long_s);
    CHECK(strlen(jg_runtime_string_get(rt, 0)) == JG_STRING_SLOT_SIZE - 1);
    CHECK(jg_runtime_string_get(rt, 0)[JG_STRING_SLOT_SIZE - 1] == '\0');

    /* The 1-based rule: handle 0 is the null string, handle 1 is slot 0. */
    CHECK(jg_runtime_string_resolve(rt, 0) == NULL);
    CHECK(jg_runtime_string_resolve(rt, 1) == jg_runtime_string_get(rt, 0));

    /* A bit-15 handle is the resource namespace even without a hook, so it
       never indexes slot 0 (1008:e9c2 has no -1 adjustment there). */
    CHECK(strcmp(jg_runtime_string_resolve(rt, 0x8001), "") == 0);
    CHECK(strcmp(jg_runtime_string_resolve(rt, 0x803E), "") == 0);

    /* Big slot indices and the bit-15 boundary. */
    CHECK(jg_runtime_string_resolve(rt, 0x7FFF)[0] == '\0');
    {
        res_string hi = { 0x8000, "z" };
        jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
        ops.string_get = res_string_get;
        ops.ctx = &hi;
        jg_runtime_destroy(rt);
        rt = jg_runtime_create(&ops);
        CHECK(rt != NULL);
        CHECK(strcmp(jg_runtime_string_resolve(rt, 0x8000), "z") == 0);
    }

    /* A NULL runtime is tolerated like an out-of-range handle. */
    CHECK(jg_runtime_string_resolve(NULL, 1)[0] == '\0');

    jg_runtime_destroy(rt);
    return 0;
}

typedef struct { uint16_t tags[8]; uint16_t lens[8]; int n; } effect_log;
static void effect_cb(void *ctx, uint16_t tag, const uint8_t *rec, uint16_t len) {
    (void)rec;
    effect_log *log = ctx;
    if (log->n < 8) { log->tags[log->n] = tag; log->lens[log->n] = len; log->n++; }
}

/* --- tag 0x04 click regions + the click event --------------------------

   18-byte records {tag, 0, uid_a, uid_b, x0, y0, x1, y1, f0, f1, f2} where
   x0..y1 are uid-encoded coordinates (word = coord - 0x7531). uid_a == 0
   registers the rectangle with uid_b as its click script; uid_a != 0 edits
   that object's click state. FUN_1008_2dc0 -> 0x39c0 / 0x346e / 0x3788, and
   the click itself is FUN_1008_2b04's tail (ea92(script, object uid, 0)). */
typedef struct {
    event_log ev;
    uint16_t  hit;          /* object handle the hit test reports */
} click_log;

static uint16_t click_hit_test(void *ctx, int32_t x, int32_t y) {
    click_log *c = ctx;
    return (x >= 100 && x < 200 && y >= 50 && y < 150) ? c->hit : 0;
}

static int16_t click_res_type(void *ctx, uint16_t uid) {
    (void)ctx; (void)uid;
    return 15;              /* every uid names a type-15 object */
}

static size_t click_region(buf_t *b, uint16_t uid_a, uint16_t uid_b,
                           int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                           uint8_t f14, uint8_t f15, uint8_t f16) {
    tag(b, 0x04);                    /* tag word, then uid_a at +2 */
    put16(b, uid_a);
    put16(b, uid_b);
    put16(b, (uint16_t)(x0 - 0x7531));   /* encode coord the way scripts do */
    put16(b, (uint16_t)(y0 - 0x7531));
    put16(b, (uint16_t)(x1 - 0x7531));
    put16(b, (uint16_t)(y1 - 0x7531));
    put8(b, f14);
    put8(b, f15);
    put8(b, f16);
    put8(b, 0);                      /* +0x11 pad: the record is 18 bytes */
    return b->n;
}

/* Tag-0x04 region rects are recorded in the *world* space of the centred 7L
   view (JUNGMAIN's res129 registers (-400,-300)-(400,300), the whole 800x600
   world), while the mouse dispatch tests screen coordinates. The port shifts
   them once at registration through `view_origin`; with the 640x480 viewport's
   (319,239) a world rect (-33,52)-(-5,78) becomes (286,291)-(314,317). */
static void click_view_origin_640(void *ctx, int16_t *x, int16_t *y) {
    (void)ctx;
    *x = 319;
    *y = 239;
}

static int test_tag4_region_world(void) {
    click_log c;
    memset(&c, 0, sizeof c);
    c.ev.repost_at = -1;
    c.hit = 0;                       /* nothing under the pointer */

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.res_type    = click_res_type;
    ops.hit_test    = click_hit_test;
    ops.call_script = event_script;
    ops.view_origin = click_view_origin_640;
    ops.ctx = &c;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    c.ev.rt = rt;

    jg_error e;
    buf_t b;
    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0x8E26, -33, 52, -5, 78, 0, 0, 0);   /* res852's rect */
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);

    size_t n_hot = 0;
    const jg_hot_group *g = jg_runtime_hot_groups(rt, &n_hot);
    CHECK(n_hot == 1);
    CHECK(g[0].rect[0] == 286 && g[0].rect[1] == 291);
    CHECK(g[0].rect[2] == 314 && g[0].rect[3] == 317);

    /* The unshifted world point no longer hits; the screen point does. */
    CHECK(jg_runtime_mouse_button(rt, 0, 60, JG_MOUSE_LEFT, true) == 0);
    CHECK(jg_runtime_mouse_button(rt, 300, 300, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(c.ev.fn[0] == (uint16_t)(0x8E26 + 0x7531));

    jg_runtime_destroy(rt);
    return 0;
}

static int test_tag4_click(void) {
    click_log c;
    memset(&c, 0, sizeof c);
    c.ev.repost_at = -1;
    c.hit = 0;

    jg_runtime_ops ops;
    memset(&ops, 0, sizeof ops);
    ops.res_type    = click_res_type;
    ops.hit_test    = click_hit_test;
    ops.call_script = event_script;
    ops.ctx = &c;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    c.ev.rt = rt;

    /* Object uid 0x8B4D names handle 0x7E (126). */
    const uint16_t obj_word = 0x8B4D;
    const uint16_t obj_handle = 0x7E;
    const uint16_t obj_script = 0x8C00;      /* -> handle 0x16CF >> 8: any */
    jg_error e;
    buf_t b;
    size_t n_hot = 0;

    /* (1) uid_a != 0 with no flags: uid_b becomes the object's click script. */
    memset(&b, 0, sizeof b);
    click_region(&b, obj_word, obj_script, 0, 0, 0, 0, 0, 0, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    c.hit = obj_handle;
    CHECK(jg_runtime_mouse_button(rt, 150, 100, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(c.ev.calls == 1);
    CHECK(c.ev.fn[0] == (uint16_t)(obj_script + 0x7531));   /* the script */
    /* Frame slots are 16-bit words: a uid above 0x7FFF reads sign-extended. */
    CHECK(c.ev.slot0[0] == (int32_t)(int16_t)obj_word);     /* arg 0 = object */
    CHECK(c.ev.slot1[0] == 0);                              /* arg 1 = 0 */

    /* The object's box is 100..199 x 50..149; outside it the hit misses and
       no region exists, so nothing is posted. */
    CHECK(jg_runtime_mouse_button(rt, 10, 10, JG_MOUSE_LEFT, true) == 0);
    CHECK(jg_runtime_event_dispatch(rt) == 0);

    /* A release never posts (2d2a only clears capture). */
    CHECK(jg_runtime_mouse_button(rt, 150, 100, JG_MOUSE_LEFT, false) == 0);

    /* (2) flag +0x10 marks it not clickable, +0x0F makes it clickable again. */
    memset(&b, 0, sizeof b);
    click_region(&b, obj_word, 0, 0, 0, 0, 0, 0, 0, 1);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_mouse_button(rt, 150, 100, JG_MOUSE_LEFT, true) == 0);

    memset(&b, 0, sizeof b);
    click_region(&b, obj_word, 0, 0, 0, 0, 0, 0, 1, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_mouse_button(rt, 150, 100, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(c.ev.slot0[1] == (int32_t)(int16_t)obj_word);

    /* (3) uid_a == 0 registers a rectangle: -100,-50 .. 100,50, script 0x8C10.
       A point inside it with no object under it runs the region script and
       the event's object argument is 0 (the original discards it). */
    c.hit = 0;
    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0x8C10, -100, -50, 100, 50, 0, 0, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    const jg_hot_group *g = jg_runtime_hot_groups(rt, &n_hot);
    CHECK(n_hot == 1);
    CHECK(g[0].rect[0] == -100 && g[0].rect[1] == -50);
    CHECK(g[0].rect[2] == 100 && g[0].rect[3] == 50);
    CHECK(g[0].script == 0x8C10 && !g[0].disabled);
    CHECK(jg_runtime_mouse_button(rt, 0, 0, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    CHECK(c.ev.fn[2] == (uint16_t)(0x8C10 + 0x7531));
    CHECK(c.ev.slot0[2] == 0);

    /* Right button posts too (WM_RBUTTONDOWN reaches the same handler). */
    CHECK(jg_runtime_mouse_button(rt, 0, 0, JG_MOUSE_RIGHT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);
    /* Middle button does not. */
    CHECK(jg_runtime_mouse_button(rt, 0, 0, 4, true) == 0);

    /* The rect is half-open on the right/bottom edge. */
    CHECK(jg_runtime_mouse_button(rt, 100, 0, JG_MOUSE_LEFT, true) == 0);
    CHECK(jg_runtime_mouse_button(rt, -100, -50, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);

    /* Re-registering the same rectangle reuses the entry. */
    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0x8C11, -100, -50, 100, 50, 0, 0, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    g = jg_runtime_hot_groups(rt, &n_hot);
    CHECK(n_hot == 1);
    CHECK(g[0].script == 0x8C11);

    /* (4) control record: +0x0F disables every region and object, +0x10
       re-enables them; with neither, +4 replaces every region's script and
       +4 == 0 drops the table (0x346e). */
    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0, 0, 0, 0, 0, 1, 1, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_mouse_button(rt, 0, 0, JG_MOUSE_LEFT, true) == 0);
    c.hit = obj_handle;
    CHECK(jg_runtime_mouse_button(rt, 150, 100, JG_MOUSE_LEFT, true) == 0);

    c.hit = 0;
    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0, 0, 0, 0, 0, 1, 0, 1);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_mouse_button(rt, 0, 0, JG_MOUSE_LEFT, true) == 1);
    CHECK(jg_runtime_event_dispatch(rt) == 1);

    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0x8C20, 0, 0, 0, 0, 1, 0, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    g = jg_runtime_hot_groups(rt, &n_hot);
    CHECK(n_hot == 1 && g[0].script == 0x8C20);

    memset(&b, 0, sizeof b);
    click_region(&b, 0, 0, 0, 0, 0, 0, 1, 0, 0);
    end(&b);
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    (void)jg_runtime_hot_groups(rt, &n_hot);
    CHECK(n_hot == 0);

    /* No hit-test op at all: clicks resolve to nothing rather than crashing. */
    jg_runtime *bare = jg_runtime_create(NULL);
    CHECK(bare != NULL);
    CHECK(jg_runtime_mouse_button(bare, 0, 0, JG_MOUSE_LEFT, true) == 0);
    jg_runtime_destroy(bare);

    jg_runtime_destroy(rt);
    return 0;
}

static int test_effect_forwarding(void) {
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x1A); put16(&b, 0); put16(&b, 0);   /* sprite, 6 bytes */
    tag(&b, 0x2D);                               /* NOP, no effect */
    tag(&b, 0x1A); put16(&b, 1); put16(&b, 2);
    end(&b);

    effect_log log; memset(&log, 0, sizeof log);
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.effect = effect_cb;
    ops.ctx = &log;

    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(log.n == 2);
    CHECK(log.tags[0] == 0x1A && log.lens[0] == 6);
    CHECK(log.tags[1] == 0x1A && log.lens[1] == 6);
    jg_runtime_destroy(rt);
    return 0;
}


/* The device's one refused load (findings/create_gate.md 5, runtime.h
   jg_runtime_refuse_create_once): BUGD's load script creates the card paper
   (type-15 resource 109) and the device loses it; the reveal's 101(109) then
   creates it. Off unless armed, one-shot when armed, and the *resource index*
   is what is named (109), not the uid (0x8B3C). */
static int test_refuse_create_once(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = all_type15_cb;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    int32_t out = 0;
    buf_t q;

    /* Armed with resource 109: the first 101(109) is refused and leaves no
       object, exactly like the device's torn-down FUN_1008_5e9a. */
    jg_runtime_refuse_create_once(rt, 109);
    memset(&q, 0, sizeof q);
    e_imm(&q, 101); e_imm(&q, 109); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(out == 0);                              /* the create reported failure */
    CHECK(jg_runtime_object_count(rt) == 0);      /* nothing instantiated */

    /* One-shot: the same create now succeeds (the reveal's path). */
    memset(&q, 0, sizeof q);
    e_imm(&q, 101); e_imm(&q, 109); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(out == 109);
    CHECK(jg_runtime_object_count(rt) == 1);

    /* One resource only: 110 is unaffected. */
    memset(&q, 0, sizeof q);
    e_imm(&q, 101); e_imm(&q, 110); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(out == 110);
    CHECK(jg_runtime_object_count(rt) == 2);
    jg_runtime_destroy(rt);

    /* Disarmed (uid 0) is the default, so a fresh runtime is unaffected. */
    rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_runtime_refuse_create_once(rt, 0);
    memset(&q, 0, sizeof q);
    e_imm(&q, 101); e_imm(&q, 109); e_call(&q, 1); e_end(&q);
    CHECK(expr_eval(rt, q.b, q.n, &out) == 0);
    CHECK(out == 109);
    CHECK(jg_runtime_object_count(rt) == 1);
    jg_runtime_destroy(rt);
    return 0;
}


/* The group key: resolve(payload[+0x0C]) (FUN_1008_5e9a 1008:5f13 -> 5f4a ->
   S_009 arg3 -> 1000:110f5 mov cx,[bp+4] -> [di+0x38]=cx), and the table stays
   sorted by it (1000:1122-1162). res109's real word is 0xFC17 -> 0x7148 =
   29000, the group the device's ctx list shows for the card paper. */
static uint8_t g_payload_grp[0x20];
static bool group_payload(void *ctx, uint16_t handle, const uint8_t **data,
                          size_t *len) {
    (void)ctx;
    if (handle < 1 || handle > 3) return false;
    memset(g_payload_grp, 0, sizeof g_payload_grp);
    /* key = init + 0x7531 (mod 0x10000): handle 1 -> 30, 2 -> 10, 3 -> 40,
       which is how res1047's 0x8AD9 reads 10 on the device. */
    uint16_t init = handle == 1 ? 0x8AED : handle == 2 ? 0x8AD9 : 0x8AF7;
    g_payload_grp[0x0C] = (uint8_t)init;
    g_payload_grp[0x0D] = (uint8_t)(init >> 8);
    *data = g_payload_grp;
    *len = sizeof g_payload_grp;
    return true;
}
static int16_t group_res_type(void *ctx, uint16_t uid) {
    (void)ctx; (void)uid;
    return 15;
}

static int test_group_key_from_payload(void) {
    jg_runtime_ops ops; memset(&ops, 0, sizeof ops);
    ops.res_type = group_res_type;
    ops.res_payload = group_payload;
    jg_runtime *rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    jg_object *a = jg_runtime_object_create(rt, 1, 1, 15);
    CHECK(a == NULL || a->group == 0);        /* primitive has no key */
    jg_runtime_destroy(rt);

    rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    /* handle 1 -> 30, 2 -> 10, 3 -> 40; the table must come out 10, 30, 40. */
    jg_runtime_object_create_keyed(rt, 1, 1, 15, 30);
    jg_runtime_object_create_keyed(rt, 2, 2, 15, 10);
    jg_runtime_object_create_keyed(rt, 3, 3, 15, 40);
    const jg_object *o = jg_runtime_objects(rt);
    CHECK(jg_runtime_object_count(rt) == 3);
    CHECK(o[0].group == 10 && o[0].handle == 2);
    CHECK(o[1].group == 30 && o[1].handle == 1);
    CHECK(o[2].group == 40 && o[2].handle == 3);
    jg_runtime_destroy(rt);

    /* The payload's own word, resolved through the uid rule (res109's 0xFC17
       reads 29000 on the device). Exercised through tag 0x02's create. */
    rt = jg_runtime_create(&ops);
    CHECK(rt != NULL);
    buf_t b; memset(&b, 0, sizeof b);
    tag(&b, 0x02); put16(&b, 0x8AD0);         /* resolves to handle 1 */
    end(&b);
    jg_error e;
    CHECK(jg_script_exec(rt, b.b, b.n, NULL, &e) == JG_OK);
    CHECK(jg_runtime_object_count(rt) == 1);
    CHECK(jg_runtime_objects(rt)[0].group == 30);
    jg_runtime_destroy(rt);
    return 0;
}

int main(void) {
    if (test_end()) return 1;
    if (test_stmt_and_return()) return 1;
    if (test_if_true()) return 1;
    if (test_if_false()) return 1;
    if (test_switch_match()) return 1;
    if (test_switch_default()) return 1;
    if (test_link_switch_match()) return 1;
    if (test_link_switch_second()) return 1;
    if (test_link_switch_default()) return 1;
    if (test_link_switch_outside()) return 1;
    if (test_link_switch_outside_default()) return 1;
    if (test_if_compare()) return 1;
    if (test_script_call()) return 1;
    if (test_script_call_nested()) return 1;
    if (test_script_call_frame_overlap()) return 1;
    if (test_objects()) return 1;
    if (test_create_and_bind()) return 1;
    if (test_behaviour_delay_then_move()) return 1;
    if (test_behaviour_timed_curve()) return 1;
    if (test_behaviour_unknown_inert()) return 1;
    if (test_behaviour_kind2_parts()) return 1;
    if (test_type13_wrapper()) return 1;
    if (test_create_keeps_bank()) return 1;
    if (test_tag20_gate()) return 1;
    if (test_table22_step()) return 1;
    if (test_frame_window_step()) return 1;
    if (test_frame_window_contract()) return 1;
    if (test_behaviour_kind6_loop()) return 1;
    if (test_behaviour_large_steps()) return 1;
    if (test_behaviour_interval_kind14()) return 1;
    if (test_behaviour_kind7_tail()) return 1;
    if (test_behaviour_kind22()) return 1;
    if (test_profile_ops()) return 1;
    if (test_mirror()) return 1;
    if (test_showhide()) return 1;
    if (test_pause_clock()) return 1;
    if (test_pause_does_not_stop_objects()) return 1;
    if (test_object_attr()) return 1;
    if (test_timers_events()) return 1;
    if (test_sprite_move()) return 1;
    if (test_poll_timers()) return 1;
    if (test_builtin_abs()) return 1;
    if (test_builtin_minmax()) return 1;
    if (test_builtin_90_91()) return 1;
    if (test_object_timers()) return 1;
    if (test_builtin_behavior_types()) return 1;
    if (test_bugdrop_card_records()) return 1;
    if (test_builtin_type15_lifecycle()) return 1;
    if (test_builtin_math()) return 1;
    if (test_builtin_fixed_point()) return 1;
    if (test_builtin_path_builtin()) return 1;
    if (test_builtin_type21()) return 1;
    if (test_input_action_layer()) return 1;
    if (test_builtin_collide()) return 1;
    if (test_iskeydown()) return 1;
    if (test_builtin_cursor()) return 1;
    if (test_builtin_cursor_reentrant()) return 1;
    if (test_builtin_107()) return 1;
    if (test_builtin_137()) return 1;
    if (test_builtin_137_semantics()) return 1;
    if (test_builtin_120()) return 1;
    if (test_tag1e_queue()) return 1;
    if (test_tag4_click()) return 1;
    if (test_tag4_region_world()) return 1;
    if (test_builtin_strcmp()) return 1;
    if (test_strcmp_pool_bounds()) return 1;
    if (test_effect_forwarding()) return 1;
    if (test_refuse_create_once()) return 1;
    if (test_group_key_from_payload()) return 1;
    printf("runtime: live executor ok\n");
    return 0;
}
