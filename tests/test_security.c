/* SPDX-License-Identifier: Apache-2.0 */
/* 安全回归：把审查复现的 5 类问题固化成永久测试。 */
#define _POSIX_C_SOURCE 200809L
#include "jinvia/jcb.h"
#include "jinvia/cap.h"
#include "jinvia/jinvia.h"
#include "jinvia/mcp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fails = 0;
static void ck(int c, const char *m, int ln) { if (!c) { printf("  FAIL line %d: %s\n", ln, m); fails++; } }

static int64_t host_a(void *ud, int64_t a) { (void)a; (*(int64_t *)ud)++; return 7; }
static int64_t host_b(void *ud, int64_t a) { (void)a; (*(int64_t *)ud)++; return 9; }
static int64_t host_slow(void *ud, int64_t a) {
    (void)ud; (void)a;
    struct timespec ts = {0, 150 * 1000 * 1000};   /* 150ms */
    nanosleep(&ts, NULL);
    return 0;
}
static int64_t vm_host_a(void *ud, uint32_t i, int64_t a) { (void)i; return host_a(ud, a); }
static int64_t vm_host_slow(void *ud, uint32_t i, int64_t a) { (void)i; return host_slow(ud, a); }

static int asm_module(const char *text, uint8_t **buf, size_t *len) {
    if (j_asm(text, buf, len) != J_OK) return -1;
    return 0;
}

/* 用给定 conf + 汇编源加载并调用，返回 rc。 */
static int load_src(JinviaRuntime *rt, const char *conf, const char *src, int64_t *out) {
    uint8_t *b = NULL; size_t n = 0;
    if (asm_module(src, &b, &n) != 0) return -999;
    int rc = jinvia_load(rt, conf, b, n);
    free(b);
    if (rc == JINVIA_OK && out) rc = jinvia_call(rt, out);
    return rc;
}

static void test_json_limits(void) {
    char *ob = NULL; size_t osz = 0;
    FILE *o = open_memstream(&ob, &osz);
    /* 200 层嵌套数组：旧实现会递归到栈溢出 */
    size_t depth = 200, n = depth * 2 + 2;
    char *s = (char *)malloc(n + 1);
    for (size_t i = 0; i < depth; i++) s[i] = '[';
    for (size_t i = 0; i < depth; i++) s[depth + i] = ']';
    s[depth * 2] = '\0';
    ck(j_mcp_handle_line("examples", s, depth * 2, o) == 0, "deep json returns", __LINE__);
    free(s);
    /* 字符串里含 U+0000：必须拒绝，不能截断后匹配到别的名字 */
    const char *nul = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"\\u0000ping\"}";
    ck(j_mcp_handle_line("examples", nul, strlen(nul), o) == 0, "nul json returns", __LINE__);
    fflush(o); fclose(o);
    ck(ob && strstr(ob, "-32700") != NULL, "deep/nul json -> parse error", __LINE__);
    free(ob);
}

static void test_capability_binding(void) {
    int64_t ca = 0, cb = 0;
    /* 注册顺序故意反过来：HOST 0 仍然必须指向 needs[0]="a"，不能变成 b。 */
    JinviaRuntime *rt = jinvia_new();
    jinvia_register_host(rt, "b", host_b, &cb);
    jinvia_register_host(rt, "a", host_a, &ca);
    const char *conf = "name: t\nneeds: a\nentry: main.jcb\n";
    const char *src = ".const 0\n.function 0 0 t\nPUSH_C 0\nHOST 0\nRET\n.end\n";
    int64_t r = 0;
    int rc = load_src(rt, conf, src, &r);
    ck(rc == J_OK && r == 7, "HOST 0 binds needs[0] regardless of registration order", __LINE__);
    ck(ca == 1 && cb == 0, "only granted-by-name host called", __LINE__);
    jinvia_free(rt);

    /* HOST 1 超出 needs 数量 -> 加载期拒绝 */
    rt = jinvia_new();
    jinvia_register_host(rt, "a", host_a, &ca);
    jinvia_register_host(rt, "b", host_b, &cb);
    const char *src2 = ".const 0\n.function 0 0 t\nPUSH_C 0\nHOST 1\nRET\n.end\n";
    ck(load_src(rt, conf, src2, &r) == JINVIA_ERR_HOSTIDX, "HOST index outside needs rejected", __LINE__);
    jinvia_free(rt);

    /* 宿主授权表：needs 是申请，grants 才是批准 */
    rt = jinvia_new();
    jinvia_register_host(rt, "a", host_a, &ca);
    const char *g_ok[] = {"a"};
    ck(jinvia_set_grants(rt, g_ok, 1) == JINVIA_OK, "set grants", __LINE__);
    ck(load_src(rt, conf, src, &r) == J_OK, "granted need loads", __LINE__);
    const char *g_no[] = {"b"};
    ck(jinvia_set_grants(rt, g_no, 1) == JINVIA_ERR_GRANT, "grant unknown host rejected", __LINE__);
    jinvia_free(rt);

    /* entry 路径穿越 */
    rt = jinvia_new();
    jinvia_register_host(rt, "a", host_a, &ca);
    const char *bad = "name: t\nneeds: a\nentry: ../../etc/passwd\n";
    ck(load_src(rt, bad, src, &r) == J_ERR_FMT, "entry path traversal rejected", __LINE__);
    const char *bad2 = "name: t\nneeds: a\nentry: sub/dir.jcb\n";
    ck(load_src(rt, bad2, src, &r) == J_ERR_FMT, "entry with slash rejected", __LINE__);
    const char *bad3 = "name: t\nneeds: a\nentry: .hidden.jcb\n";
    ck(load_src(rt, bad3, src, &r) == J_ERR_FMT, "entry leading dot rejected", __LINE__);
    jinvia_free(rt);
}

static void test_time_and_host_budget(void) {
    /* 墙钟预算：宿主阻塞 150ms，预算 30ms -> 返回后立刻判超时 */
    uint8_t *b = NULL; size_t n = 0;
    ck(asm_module(".const 0\n.function 0 0 f\nPUSH_C 0\nHOST 0\nRET\n.end\n", &b, &n) == 0, "asm slow", __LINE__);
    JModule m;
    ck(j_parse(b, n, &m) == J_OK, "parse slow", __LINE__);
    free(b);
    JVM *vm = j_vm_new(&m);
    j_vm_set_host(vm, vm_host_slow, NULL);
    j_vm_set_time_budget(vm, 30);
    int64_t r = 0;
    ck(j_vm_call(vm, 0, NULL, 0, &r) == J_ERR_TIMEOUT, "wall clock covers blocking host call", __LINE__);
    ck(j_vm_last_error(vm) == J_ERR_TIMEOUT, "last_error distinguishes timeout", __LINE__);
    j_vm_free(vm); j_free(&m);

    /* 宿主调用配额 */
    const char *many =
        ".const 0\n.function 0 0 f\n"
        "PUSH_C 0\nHOST 0\nDROP\nPUSH_C 0\nHOST 0\nDROP\nPUSH_C 0\nHOST 0\nDROP\n"
        "PUSH_C 0\nHOST 0\nDROP\nPUSH_C 0\nHOST 0\nDROP\nPUSH_C 0\nRET\n.end\n";
    ck(asm_module(many, &b, &n) == 0, "asm many", __LINE__);
    ck(j_parse(b, n, &m) == J_OK, "parse many", __LINE__);
    free(b);
    vm = j_vm_new(&m);
    j_vm_set_host(vm, vm_host_a, &r);
    j_vm_set_host_budget(vm, 3);
    ck(j_vm_call(vm, 0, NULL, 0, &r) == J_ERR_HOSTBUDGET, "host call quota enforced", __LINE__);
    j_vm_free(vm); j_free(&m);
}

static void test_module_limits(void) {
    uint8_t tiny[4] = {'J', 'C', 'B', 1};
    JModule m;
    ck(j_parse(tiny, (size_t)J_MAX_MODULE_BYTES + 1, &m) == J_ERR_LIMIT, "oversized module rejected before read", __LINE__);
}

int main(void) {
    test_json_limits();
    test_capability_binding();
    test_time_and_host_budget();
    test_module_limits();
    if (fails) { printf("test_security: %d FAIL\n", fails); return 1; }
    printf("test_security: ALL PASS\n");
    return 0;
}
