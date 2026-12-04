/* SPDX-License-Identifier: Apache-2.0 */
#include "jinvia/jinvia.h"
#include "jinvia/cap.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JINVIA_MAX_HOST 64
#define JINVIA_MAX_CONF (64u * 1024u)
#define JINVIA_DEFAULT_HOST_CALLS 1000000ULL

typedef struct { char name[64]; JinviaHostFn fn; void *ud; uint8_t granted; } JHost;

struct JinviaRuntime {
    JHost hosts[JINVIA_MAX_HOST];
    int   nhosts;
    JLimits lim;
    uint64_t lim_millis;     /* 墙钟时间预算(ms) */
    uint64_t lim_host_calls;  /* 单次调用 HOST 次数上限 */
    /* 当前已加载能力 */
    SrCap   cap;
    JModule mod;
    JVM    *vm;
    uint32_t entry;
    int     loaded;
    /* needs[i] -> 已注册宿主的下标。HOST 指令的操作数 k 指向 needs[k]，
     * 而不是宿主注册顺序：绑定由能力名决定，换注册顺序不会改变语义。 */
    int     host_map[JINVIA_MAX_HOST];
    int     grants_locked;   /* 宿主调用过 jinvia_set_grants 后，授权表才是权威 */
    char    last_err[192];
};

static void set_err(JinviaRuntime *rt, const char *msg) {
    if (!rt) return;
    snprintf(rt->last_err, sizeof(rt->last_err), "%s", msg ? msg : "");
}

static int find_host(JinviaRuntime *rt, const char *name) {
    for (int i = 0; i < rt->nhosts; i++)
        if (strcmp(rt->hosts[i].name, name) == 0) return i;
    return -1;
}

static int64_t host_bridge(void *ud, uint32_t idx, int64_t arg) {
    JinviaRuntime *rt = (JinviaRuntime *)ud;
    if (!rt || idx >= (uint32_t)rt->cap.needs_count) return 0;
    int hi = rt->host_map[idx];
    if (hi < 0 || hi >= rt->nhosts) return 0;
    return rt->hosts[hi].fn ? rt->hosts[hi].fn(rt->hosts[hi].ud, arg) : 0;
}

JinviaRuntime *jinvia_new(void) {
    JinviaRuntime *rt = (JinviaRuntime *)calloc(1, sizeof(JinviaRuntime));
    if (!rt) return NULL;
    rt->lim = j_vm_default_limits();
    rt->lim_host_calls = JINVIA_DEFAULT_HOST_CALLS;
    for (int i = 0; i < JINVIA_MAX_HOST; i++) rt->host_map[i] = -1;
    return rt;
}

static void unload(JinviaRuntime *rt) {
    if (!rt) return;
    if (rt->vm) { j_vm_free(rt->vm); rt->vm = NULL; }
    if (rt->loaded) { j_free(&rt->mod); }
    memset(&rt->mod, 0, sizeof(rt->mod));
    memset(&rt->cap, 0, sizeof(rt->cap));
    rt->loaded = 0; rt->entry = 0;
    for (int i = 0; i < JINVIA_MAX_HOST; i++) rt->host_map[i] = -1;
}

void jinvia_free(JinviaRuntime *rt) {
    if (!rt) return;
    unload(rt);
    free(rt);
}

int jinvia_register_host(JinviaRuntime *rt, const char *name, JinviaHostFn fn, void *ud) {
    if (!rt || !name || !fn) return JINVIA_ERR_NULL;
    int existing = find_host(rt, name);
    if (existing >= 0) return existing;   /* 幂等：重复注册同一名字不产生歧义 */
    if (rt->nhosts >= JINVIA_MAX_HOST) return J_ERR_LIMIT;
    int idx = rt->nhosts;
    size_t n = strlen(name); if (n >= sizeof(rt->hosts[idx].name)) return J_ERR_LIMIT;
    memcpy(rt->hosts[idx].name, name, n + 1);
    rt->hosts[idx].fn = fn; rt->hosts[idx].ud = ud;
    rt->hosts[idx].granted = 1;          /* 默认：注册即可用（兼容旧行为） */
    rt->nhosts++;
    return idx;
}

int jinvia_set_grants(JinviaRuntime *rt, const char *const *grants, int ngrants) {
    if (!rt) return JINVIA_ERR_NULL;
    if (ngrants < 0 || (ngrants > 0 && !grants)) return JINVIA_ERR_NULL;
    rt->grants_locked = 1;
    for (int i = 0; i < rt->nhosts; i++) rt->hosts[i].granted = 0;
    for (int i = 0; i < ngrants; i++) {
        int hi = find_host(rt, grants[i]);
        if (hi < 0) return JINVIA_ERR_GRANT;   /* 授权表里出现未注册的名字：配置错误 */
        rt->hosts[hi].granted = 1;
    }
    return JINVIA_OK;
}

int jinvia_set_time_budget(JinviaRuntime *rt, uint64_t ms) {
    if (!rt) return JINVIA_ERR_NULL;
    rt->lim_millis = ms;
    if (rt->vm) j_vm_set_time_budget(rt->vm, ms);
    return JINVIA_OK;
}

int jinvia_set_host_budget(JinviaRuntime *rt, uint64_t max_calls) {
    if (!rt) return JINVIA_ERR_NULL;
    rt->lim_host_calls = max_calls;
    if (rt->vm) j_vm_set_host_budget(rt->vm, max_calls);
    return JINVIA_OK;
}

int jinvia_set_limits(JinviaRuntime *rt, uint64_t max_steps, uint32_t max_stack, uint32_t max_frames) {
    if (!rt) return JINVIA_ERR_NULL;
    JLimits l; l.max_steps = max_steps; l.max_stack = max_stack; l.max_frames = max_frames;
    rt->lim = l;
    if (rt->vm) j_vm_set_limits(rt->vm, l);
    return JINVIA_OK;
}

/* entry 只能是同一目录下的普通文件名：拒绝路径分隔符、.. 和绝对路径，
 * 防止 capacity.conf 把 MCP server 指向 ../../etc/passwd 之类的文件。 */
static int entry_is_safe(const char *e) {
    if (!e || !e[0]) return 1;                 /* 缺省由调用方补 main.jcb */
    if (strlen(e) >= SR_ENTRY_MAX) return 0;
    if (strstr(e, "..")) return 0;
    if (strchr(e, '/') || strchr(e, '\\')) return 0;
    if (e[0] == '.') return 0;
    return 1;
}

int jinvia_load(JinviaRuntime *rt, const char *conf_text, const uint8_t *jcb, size_t jcb_len) {
    if (!rt || !conf_text || (!jcb && jcb_len)) return JINVIA_ERR_NULL;
    unload(rt);
    set_err(rt, "");

    if (strlen(conf_text) > JINVIA_MAX_CONF) { set_err(rt, "capability.conf too large"); return J_ERR_LIMIT; }
    if (jcb_len > J_MAX_MODULE_BYTES) { set_err(rt, "bytecode module too large"); return J_ERR_LIMIT; }

    /* 1) 解析能力声明 */
    SrCap cap;
    if (sr_cap_parse(conf_text, &cap) != 0) { set_err(rt, "bad capability.conf"); return J_ERR_FMT; }
    rt->cap = cap;
    if (!entry_is_safe(cap.entry)) { set_err(rt, "unsafe entry path"); return J_ERR_FMT; }

    /* 2) 权限闸：needs 是“申请”，宿主注册 + 宿主授权才是“批准”。
     *    默认拒绝：任何一个 need 未注册或未授权，整个能力不加载。 */
    if (cap.needs_count > JINVIA_MAX_HOST) { set_err(rt, "too many needs"); return J_ERR_LIMIT; }
    for (int i = 0; i < cap.needs_count; i++) {
        int hi = find_host(rt, cap.needs[i]);
        if (hi < 0) { set_err(rt, "host capability not registered (default deny)"); return JINVIA_ERR_NEEDS; }
        if (rt->grants_locked && !rt->hosts[hi].granted) { set_err(rt, "host capability not granted (default deny)"); return JINVIA_ERR_NEEDS; }
        rt->host_map[i] = hi;
    }

    /* 3) 解析字节码并做独立静态校验 */
    int prc = j_parse(jcb, jcb_len, &rt->mod);
    if (prc != J_OK) { memset(&rt->mod, 0, sizeof(rt->mod)); set_err(rt, "bad bytecode header/sections"); return J_ERR_FMT; }
    { int vrc = j_verify(&rt->mod); if (vrc != J_OK) { j_free(&rt->mod); memset(&rt->mod, 0, sizeof(rt->mod)); set_err(rt, "bytecode failed verification"); return vrc; } }
    rt->loaded = 1;

    /* 4) 扫描 HOST 指令：k 必须落在 needs 范围内。HOST k 永远只能调用
     *    needs[k]，因此字节码无法引用一个它没有申请（并被宿主批准）的能力。 */
    for (uint32_t f = 0; f < rt->mod.nfuncs; f++) {
        JInstr *ins; uint32_t n;
        if (j_decode(rt->mod.funcs[f].code, rt->mod.funcs[f].code_len, &ins, &n) != J_OK) { unload(rt); set_err(rt, "bytecode decode failed"); return J_ERR_FMT; }
        int bad = 0;
        for (uint32_t k = 0; k < n; k++) {
            if (ins[k].op != OP_HOST) continue;
            if (ins[k].arg >= (uint32_t)rt->cap.needs_count) { bad = 1; break; }
        }
        free(ins);
        if (bad) { unload(rt); set_err(rt, "HOST index outside declared needs"); return JINVIA_ERR_HOSTIDX; }
    }

    /* 5) 建 VM、接桥、设预算 */
    rt->vm = j_vm_new(&rt->mod);
    if (!rt->vm) { unload(rt); set_err(rt, "out of memory"); return J_ERR_OOM; }
    j_vm_set_host(rt->vm, host_bridge, rt);
    j_vm_set_limits(rt->vm, rt->lim);
    j_vm_set_time_budget(rt->vm, rt->lim_millis);
    j_vm_set_host_budget(rt->vm, rt->lim_host_calls);

    /* 6) 入口：按能力名匹配 export，否则函数 0 */
    rt->entry = 0;
    for (uint32_t i = 0; i < rt->mod.nexports; i++)
        if (strcmp(rt->mod.export_names[i], cap.name) == 0) { rt->entry = rt->mod.export_idx[i]; break; }
    return JINVIA_OK;
}

int jinvia_call_args(JinviaRuntime *rt, const int64_t *args, uint32_t nargs, int64_t *result) {
    if (!rt) return JINVIA_ERR_NULL;
    if (!rt->loaded || !rt->vm) return JINVIA_ERR_NOLOAD;
    if (!result) return JINVIA_ERR_NULL;
    if (nargs && !args) return JINVIA_ERR_NULL;
    int rc = j_vm_call(rt->vm, rt->entry, args, nargs, result);
    if (rc != J_OK) set_err(rt, "execution failed");
    return rc;
}

int jinvia_call(JinviaRuntime *rt, int64_t *result) {
    return jinvia_call_args(rt, NULL, 0, result);
}

int jinvia_entry_nparams(JinviaRuntime *rt) {
    if (!rt || !rt->loaded || !rt->vm) return -1;
    if (rt->entry >= rt->mod.nfuncs) return -1;
    return (int)rt->mod.funcs[rt->entry].nparams;
}
uint32_t jinvia_mem_size(JinviaRuntime *rt) {
    if (!rt || !rt->loaded || !rt->vm) return 0;
    return j_vm_mem_size(rt->vm);
}
uint32_t jinvia_static_size(JinviaRuntime *rt) {
    if (!rt || !rt->loaded) return 0;
    return rt->mod.data_len;
}
int jinvia_mem_write(JinviaRuntime *rt, uint32_t off, const void *src, uint32_t len) {
    if (!rt || !rt->loaded || !rt->vm) return JINVIA_ERR_NOLOAD;
    return j_vm_mem_write(rt->vm, off, src, len);
}

const char *jinvia_cap_name(JinviaRuntime *rt) {
    return (rt && rt->loaded) ? rt->cap.name : NULL;
}
int jinvia_host_count(JinviaRuntime *rt) { return rt ? rt->nhosts : 0; }
const char *jinvia_last_error(JinviaRuntime *rt) { return rt ? rt->last_err : "null runtime"; }
