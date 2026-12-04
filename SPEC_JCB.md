# Jinvia 字节码格式 v0 (JCB — Jinvia Capability Bytecode)

> 不是 WASM。是 Jinvia 自己的、纯 C 实现、极小的一套栈式字节码。
> 目标：几十条指令、固定宽度（无变长编码）、任何有 C 编译器的地方都能跑。

## 文件头
    "JCB"                3 字节魔数 (0x4A 0x43 0x42)
    version u8           = 0x01

## 区段（每个区段：id u8，size u32 小端，payload[size]）
    id=1 CONSTS   常量池：count u32，随后 count × i64（小端）
    id=2 FUNCS    函数：count u32，然后每函数 { nparams u32, nlocals u32, code_len u32, code[code_len] }
    id=3 MEMORY   线性内存：pages u32（每页 4096 字节，上限 16 页）
    id=4 GLOBALS  全局变量：count u32，随后 count × i64 初始值
    id=5 DATA     线性内存初始字节：直接是 payload[size]，加载时拷贝到 mem[0..size)
    id=7 EXPORTS  导出：count u32，然后每条 { namelen u16, name[], funcidx u32 }
    其它 id 一律按 size 跳过（向前兼容）

    上限：模块 <= 8 MiB，全模块代码 <= 4 MiB，DATA <= 内存大小；DATA 必须落在 MEMORY 内。

## 指令集 ISA（i64 栈机，全部固定宽度，操作数 u32 小端）
    0x00 NOP
    0x01 PUSH_C  k(u32)   ; 把 consts[k] 压栈
    0x02 DUP              ; 复制栈顶
    0x03 DROP             ; 丢弃栈顶
    0x04 LGET    i(u32)   ; 压入局部 i
    0x05 LSET    i(u32)   ; 弹出并写入局部 i
    0x10 ADD   0x11 SUB   0x12 MUL   0x13 DIV   0x14 MOD
    0x20 EQ    0x21 LT    0x22 GT    0x23 LE    0x24 GE   ; 结果为 0/1
    0x30 JMP   t(u32)     ; 跳到指令下标 t
    0x31 JZ    t(u32)     ; 弹栈；为 0 则跳到 t
    0x32 JNZ   t(u32)     ; 弹栈；非 0 则跳到 t
    0x40 CALL  f(u32)     ; 调用函数 f
    0x41 RET              ; 返回栈顶作为该函数返回值
    0x50 HOST  h(u32)     ; 调用宿主函数 h —— 沙箱边界：h 是能力声明中的 needs[h]
    0x70 G_GET g(u32)     ; 压入全局 g
    0x71 G_SET g(u32)     ; 弹出并写入全局 g
    0x7F TRAP             ; 立即中止（数组越界等确定性失败）
    0xFF HALT             ; 停机

    线性内存（每次访问都做边界检查，越界 = 干净中止，绝不越界读写）：
    0x60 MEM_LOAD / 0x61 MEM_STORE（i64）
    0x62 MEM_LOAD8 / 0x63 MEM_STORE8（字节，零扩展）
    0x64 MEM_LOAD32 / 0x65 MEM_STORE32（低 32 位）
    0x66 MEM_FILL / 0x67 MEM_COPY / 0x68 MEM_SIZE

    其余为位运算（AND/OR/XOR/SHL/SHR/NOT）、SWAP/OVER，以及 F64/F32 浮点指令；
    完整 opcode 见 `include/jinvia/jcb.h`。

## 为什么原创这套
- 固定宽度操作数 → 读取层简单到爆，纯 C 几十行，无变长编码坑。
- 只有 ~23 条指令 → 一个人能写全、能写对、能被 ASan/Valgrind 全量覆盖。
- 不和 wasm3/Wasmtime 抢赛道 —— 这是 Jinvia 自己的地板。

## 实现上限（安全护栏）
- 函数 nparams <= 16，nlocals <= 1024（解析期拒绝超限，防参数数组越界）
- 指令数/常量数/区段重复 均在解析或校验期拒绝
- 算术：i64 加减乘按二补回绕（无 UB）；除/模拦截 y==0 与 INT64_MIN/-1（防 SIGFPE）
