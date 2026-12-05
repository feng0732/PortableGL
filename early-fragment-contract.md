# PortableGL 早期片元处理约定分析（early-fragment contract）

> 分析对象：`portablegl.h`（单文件软件光栅器，当前分支 `task/445`）
> 关注约定：创建片元程序时由调用方声明的 `fragdepth_or_discard` 标志，及其对深度/模板提前处理、最终颜色与遮挡状态的影响。
> 证据约定：每条结论后标注 `portablegl.h:<行号>`。**【已确定】** 表示可由源码直接验证；**【证据不足】** 表示源码中没有对应机制或测试，结论只能基于一般语义推断。

---

## 1. 约定是什么：一个纯声明、无条件信任的布尔标志

片元程序在创建时接收最后一个参数 `fragdepth_or_discard`，含义是"该片元着色器（FS）是否会写 `gl_FragDepth` 或执行 discard"：

- 文档注释（头文件内嵌用户文档）：
  > "the last parameter is whether the fragment shader writes to gl_FragDepth or discard. When it is false, PGL may do early fragment processing (scissor, depth, stencil etc) for a minor performance boost but canonicaly these happen after the frag shader" — `portablegl.h:253-257`
- 两个创建入口都只是把该值原样存入 `glProgram.fragdepth_or_discard`，不做任何校验：
  - `pglCreateProgram(...)`：`portablegl.h:14684-14706`（结构体字段定义见 `portablegl.h:3463`）
  - `pglCreateFragProgram(...)`：`portablegl.h:17321-17338`
- `glUseProgram` 把它复制到上下文 `c->fragdepth_or_discard`：`portablegl.h:14733`（上下文字段 `portablegl.h:4033`，初始化默认 `GL_FALSE`：`portablegl.h:12168`）。

**【已确定】** PGL 的 FS 是普通 C 函数指针（`frag_func`，`portablegl.h:3451`），引擎无法静态分析它是否真的写 `builtins->gl_FragDepth`（字段定义 `portablegl.h:3444`）或 `builtins->discard`（`portablegl.h:3445`）。全文件检索不到任何针对该标志与回调实际行为一致性的 `PGL_ASSERT`/`PGL_ERR`/警告——**声明责任完全在程序作者，引擎无条件信任**。内置标准着色器全部声明 `GL_FALSE`（`portablegl.h:18903-18913`），且这些 FS 确实不写 `gl_FragDepth`、不 discard（如 `pgl_identity_fs`，`portablegl.h:18681-18685`），自身是自洽的。

仓库中存在一个真实的"声明与行为不一致"样例：`demos/pointsprites.c:83,87` 用 `GL_FALSE` 创建程序，而其 FS 在 `demos/pointsprites.c:169,184,196` 执行 `builtins->discard = GL_TRUE`。作者自己在 `demos/pointsprites.c:82` 注明：
> "shaders both use discard but since there's nothing overlapping it doesn't actually affect anything"

即作者清楚该误报只在"没有重叠片元、深度/模板结果无人观察"时才无害。

---

## 2. 执行过程：两条互斥的片元路径

所有图元光栅化器（点、普通线、宽线、抗锯齿线、三角形填充）在每个候选像素上执行同一个二选一模式。标志在光栅化入口从当前程序取出到局部变量，例如：

- 三角形：`portablegl.h:9579`
- 点：`portablegl.h:7789`
- 粗线：`portablegl.h:8461`
- 抗锯齿线：`portablegl.h:8702`、`portablegl.h:8811`

### 2.1 标志为 `GL_FALSE`：早期路径（early）

三角形中的关键代码（`portablegl.h:9614-9646`）：

```c
// early testing if shader doesn't use fragdepth or discard
if (!fragdepth_or_discard && !fragment_processing(ix, iy, z)) {
    continue;                       // 深度/模板失败：FS 完全不执行
}
...
builtins.discard = GL_FALSE;
builtins.gl_FragDepth = z;         // 窗口 z 作为初值
c->programs...fragment_shader(...); // 执行 FS
if (!builtins.discard) {
    draw_fragment(&builtins, ix, iy, fragdepth_or_discard); // 第三参=0
}
```

点路径同构：`portablegl.h:7819-7832`；线路径写法为 `if (fragdepth_or_discard || fragment_processing(...))`（短路或，等价）：`portablegl.h:8522,8551,8580,8610,8758,8853,...`。

`draw_fragment` 在 `do_frag_processing==0` 时**跳过** `fragment_processing`，直接写颜色：`portablegl.h:10179-10188`。

**【已确定】此路径下的生效顺序与副作用：**

1. 模板测试先于深度测试；模板失败立即执行 sfail 操作并返回失败：`portablegl.h:9999-10004`（`stencil_test` 在 `9874-9901`，按 `gl_FrontFacing` 选前/后面参数，朝向在光栅化前逐三角形写入 `portablegl.h:8351`）。
2. 深度测试使用的是**光栅化器算出的窗口空间 z**（三角形 `z` 见 `portablegl.h:9609-9612`），而非 FS 可能写入的任何值。失败时：模板 dpfail 已在返回前执行（`portablegl.h:10028-10029,10043-10046`），深度不写（`10031-10032,10048-10050`）。
3. 深度通过时，若 `depth_mask` 为真，**深度缓冲在 FS 执行之前就被写入**：浮点深度 `portablegl.h:10033-10034`；定点深度 `portablegl.h:10052-10054`。
4. 深度测试关闭但模板开启时，按"深度视为通过"执行 dppass 模板操作：`portablegl.h:10057-10060`。
5. 之后才运行 FS；`builtins.discard` 为真时只跳过颜色写入（`portablegl.h:9643-9646`），**但第 1–4 步的深度/模板修改已经落盘，无法回滚**。
6. 颜色（含混合、逻辑操作、颜色掩码）只在 FS 之后由 `draw_pixel_fb` / `draw_pixel_color_rt` 写入：`portablegl.h:10071-10098,10102-10151,10185-10210`。

### 2.2 标志为 `GL_TRUE`：规范顺序路径（late）

`fragment_processing` 被推迟到 FS 之后，由 `draw_fragment` 调用，且测试使用 `b->gl_FragDepth`（FS 可改写）：

```c
static void draw_fragment(Shader_Builtins* b, int x, int y, int do_frag_processing)
{
    if (do_frag_processing && !fragment_processing(x, y, b->gl_FragDepth))
        return;
    ... // 写颜色
}
```
— `portablegl.h:10179-10183`；各光栅化器传入 `fragdepth_or_discard` 作为第三参，如 `portablegl.h:9645,7832,8529`。

**【已确定】此路径下：** FS 先执行；若 `builtins.discard` 为真，调用方在进入 `draw_fragment` 前就跳过（`portablegl.h:9643-9646` 等），**深度/模板/颜色全部不写**——这是与 OpenGL 规范顺序一致的行为。若 FS 改写了 `builtins->gl_FragDepth`，深度测试与写入都以新值为准（`portablegl.h:10181`）。头注释也说明 `gl_FragDepth` 被刻意做成可读/写、初值等于 `gl_FragCoord.z`，使得这里可以统一使用它：`portablegl.h:10036-10037`。

### 2.3 不受该标志影响的旁路

- `pglDrawFrame` / `pglDrawFrame2` 全屏辅助 API 直接调用 FS 并以 `GL_FALSE` 走 `draw_pixel`，明确"scissor/stencil/depth aren't used"：`portablegl.h:17346-17367`（注释在 `17363`）。
- 编译期定义 `PGL_NO_DEPTH_NO_STENCIL` 时，`fragment_processing` 在 `#else` 分支被整体替换为恒真返回：`portablegl.h:10063-10066`（恒真语句在 `10065`），标志变为纯性能提示，两条路径输出完全相同。该构建配置有专门的测试 makefile：`testing/run_tests_no_depth_no_stencil.make:49,56`。

---

## 3. 最终可见颜色与遮挡状态分别由哪个阶段决定

### 3.1 遮挡状态（深度/模板缓冲的内容）

| 程序声明 | 遮挡判定所用深度值 | 判定时机 | discard 能否阻止深度/模板写入 |
|---|---|---|---|
| `GL_FALSE`（early） | 光栅化器窗口 z，**忽略 FS 对 `gl_FragDepth` 的改写** | FS 之前（`portablegl.h:9615` 等） | **不能**。失败/通过的模板 op 与通过后的深度写在 FS 前已生效（`9999-10054`） |
| `GL_TRUE`（late） | `b->gl_FragDepth`，即 FS 的最终值 | FS 之后（`portablegl.h:10181`） | 能。discard 在调用 `draw_fragment` 前短路（`9643-9646`） |

补充【已确定】：

- 模板 op 的三分支选择（sfail / dpfail / dppass）由两次测试结果驱动：`stencil_op` 的 `op = (!stencil) ? ops[0] : ((!depth) ? ops[1] : ops[2])`，`portablegl.h:9922`；具体写回受写掩码控制，`portablegl.h:9949-9955`。
- 无深度缓冲时深度测试隐式禁用、不读不写 Z：`portablegl.h:10008-10009`。
- `glClear` 对深度/模板的清除受 `depth_mask`/写掩码与剪刀区限制，与逐片元路径相互独立：`portablegl.h:14234-14263`、`11803-11838`。

### 3.2 最终可见颜色

**【已确定】颜色永远在 FS 之后确定**，两条路径都一样，依次经过：FS 输出 `gl_FragColor`/`gl_FragData`（`portablegl.h:3442-3443`）→ 混合 `blend_pixel`（`9656` 起）→ 逻辑操作（`10089-10091`）→ 颜色掩码（`10093-10095`、`10117-10128,10141-10148`）→ 落盘。early 路径下 FS 被跳过的片元（早期测试失败）自然保持目标像素原色；discard 同样只抑制颜色写。

因此两个问题的答案是分离的：

- **颜色**：由 FS 及其后的逐片元颜色操作决定（FS 不执行则保持原色）。
- **遮挡（Z/Stencil 缓冲）**：`GL_FALSE` 时在 FS **之前**定案且不可被 FS 撤销；`GL_TRUE` 时在 FS **之后**、以 FS 输出的深度定案。

---

## 4. 各类图元共用同一套可复算的深度规则

**【已确定】点、线（4 个斜率分支 + 宽线 + AA 线）、三角形的遮挡结论由同一条深度链与同一个 `fragment_processing` 函数解释**，没有图元专属的测试分支：

1. 顶点着色器输出裁剪空间 `gl_Position`（`portablegl.h:7690,7696`），视口矩阵变换到屏幕空间（`pgl_screen_space_vert`，`8010-8015`；视口矩阵 `make_viewport_m4`，`5145` 起，其 z 行为为单位映射 `mat[10]=1, mat[14]=0`，`5172-5173`）。
2. 透视除法 `v4_to_v3h`：`portablegl.h:1751-1755`。
3. NDC z∈[-1,1] 经 `rsw_mapf(z,-1,1,depth_range_near,depth_range_far)` 映射到窗口 z（公式 `(x-a)/(b-a)*(d-c)+c`，`2173-2176`）：
   - 三角形：`9612`；点：`7779`；各类线：`8481-8482,8714-8715,8834-8835,8975-8976`。
   - `depth_range_*` 由 `glDepthRange[f]` 钳到 [0,1]：`14175-14184`，默认 0/1：`12157-12158`。
4. 多边形偏移在映射后的窗口 z 上相加：三角形 `9611`（偏移量 `calc_poly_offset`，`9373-9393`，按屏幕空间最大深度斜率 × factor + units×1e-6）；点 `7778`；线 `8517,8757,8986` 等。
5. 三角形片元 z 为重心坐标插值：`z = alpha*hp0.z + beta*hp1.z + gamma*hp2.z`（`9609`）；线为端点线性插值 `z=(1-t)*z1+t*z2`（如 `8516,8756`）；点为常量（`7779`）。
6. 测试与写回统一在 `fragment_processing`：浮点附件用浮点比较（`10011-10034`）；定点缓冲把窗口 z 乘 `PGL_MAX_Z` 量化（D24S8 为 24 位 `0xFFFFFF`，`1005`；D16 为 16 位 `0xFFFF`，`982`；量化点 `10039`），再走 `depthtest`（`7879-7901`，8 种比较函数齐备）。

可复算性含义：给定相同的裁剪空间顶点、`glDepthRange`、多边形偏移参数与缓冲格式，任意图元的任一片元，其参与测试的 z 都能按上述 1–6 步独立算出；early 与 late 两条路径的唯一差别只是"取 z 的时刻/来源"（光栅化 z vs FS 后的 `gl_FragDepth`）与"测试时机"，比较函数、量化、写掩码规则完全相同。

另需注意两个边界事实【已确定】：

- 剪刀测试不在 `fragment_processing` 内（旧代码已注释，`9980-9987`），而是在光栅化覆盖阶段通过 `pgl_viewport_raster_rect` 统一收缩遍历矩形（`7539-7566`；三角形 `9545-9557`，线用 `LINE_XY` 宏 `7569`，点直接比 `lx/uy` `7806-7817`）。所以文档把 scissor 与 depth/stencil 并列为"early fragment processing"（`255`）只是笼统说法，scissor 实际上在更早的覆盖阶段对两条路径一视同仁。
- 深度裁剪发生在光栅化之前：`gl_clipcode` 生成 z 超界位（`7578-7579`，受 `GL_DEPTH_CLAMP` 控制），由 `clip_zmin/clip_zmax`（`9164-9171`）裁剪。能进入光栅化的片元，其 NDC z 已在 [-1,1]（或被 clamp），但窗口 z 仍可能因多边形偏移落到深度范围之外（源码自己在 `7778` 留有疑问注释）——定点量化 `z * PGL_MAX_Z` 不做钳制（`10039`），其回绕/截断行为【证据不足】：仓库中没有针对该越界情形的测试。

---

## 5. 与 OpenGL 逐片元操作语义的差别

### 5.1 OpenGL 基准语义（对照系，非本仓库源码证据）

下列为 OpenGL 既定语义，用于对照，不属于对 PGL 源码的判断：

1. 规范顺序（OpenGL 4.6 核心规范 §17.4 逐片元操作）：裁剪/遮挡查询 → 模板测试 → 深度测试 → 混合 → 逻辑操作 → 写掩码。
2. 实现可以在不改变结果的前提下把深度/模板测试提前（early-z 优化）；但**片元着色器静态写 `gl_FragDepth` 会使片元变为"依赖深度的片元"，隐式禁用提前深度优化**；`discard`（及 `demote`）的片元不产生任何缓冲写入。
3. `layout(early_fragment_tests) in;` 可强制提前；此时即使 FS 中 `discard`，规范要求该被丢弃片元的深度/模板写入也被抑制（stencil/depth 在 discard 情形下回滚）。
4. 遮挡查询（`GL_SAMPLES_PASSED` 等）使"片元是否通过测试"成为可观察结果，约束了优化的自由度。

### 5.2 PGL 的实质差别

**【已确定】差别 A：优化合法性由人工声明保证，而非由着色器行为推断。**
真实 GL 驱动通过静态分析识别 `gl_FragDepth` 写与 discard，自动选择安全顺序；PGL 用一个 C 侧布尔标志代替分析，声明错误时引擎不会报错也不会回退（无任何校验，见第 1 节）。PGL 也没有 `early_fragment_tests` 限定符这种"强制提前"的独立机制——标志同时承担了"声明能力"和"选择调度"两个职责。

**【已确定】差别 B：误报 `GL_FALSE`（实际写 `gl_FragDepth` 或 discard）时，出现 GL 中不合法的可观察行为。**

- *实际 discard 但声明 early*：early 路径在 FS 前完成模板 op 与深度写（`9999-10054`），FS 随后的 discard 只拦住颜色（`9643-9646`）。结果：被丢弃片元仍然修改 Z/Stencil。这与 GL 规范顺序相反，也与 GL 的 `early_fragment_tests` 语义相反（后者要求 discard 抑制 Z/Stencil 写）。`demos/pointsprites.c:82-87,169,184,196` 就是该情形的活例，仅因场景无重叠而掩盖了后果。
- *实际写 `gl_FragDepth` 但声明 early*：early 测试与写回用的是光栅化 z（`9615` 传的是局部 `z`；深度写在 `10034/10053`），FS 对 `builtins->gl_FragDepth` 的赋值在 `draw_fragment` 中因 `do_frag_processing==0` 根本不被读取（`10181` 的条件短路）。即**着色器作者改深度的意图被静默忽略**，而 GL 中此写法必然生效（并隐式关闭 early-z）。

**【已确定】差别 C：漏报 `GL_TRUE`（实际两样都不做）只有性能差异，没有结果差异。**
late 路径用 FS 后的 `gl_FragDepth` 做测试，而该值的初值就是光栅化窗口 z（三角形 `9636`、点 `7829`、线 `8525` 等），FS 不改它时两次测试输入相同；测试函数、模板 op、写掩码完全共用。因此漏报是保守安全的，只损失"跳过 FS 调用与插值"的优化收益（early 失败时 `continue`，省掉 `9619-9642` 的插值与回调）。

**【已确定】差别 D：PGL 缺少若干在 GL 中约束/暴露该差异的机制。**

- 无遮挡查询：全文件无 occlusion/query 相关符号（检索为空），"通过测试的片元数"不可观察，误报的影响只能通过缓冲内容间接体现。
- 无 alpha test（固定功能已在 GL 3.x 移除，PGL 同样没有），discard 是唯一的片元杀死手段，使得声明错误的后果集中在 Z/Stencil 而非多个测试环节。
- 剪刀测试的实现位置不同（见第 4 节），但两条路径行为一致，不构成语义差别。

**【证据不足】差别 E：并发/顺序相关的可观察性。** 当前 OpenMP 并行实际被注释掉（`17352`；三角形循环内仅保留为 OpenMP 准备的注释 `9638-9639`），单线程内同像素片元按绘制顺序串行处理，early 与 late 的写顺序一致。若将来启用并行，early 路径"先写 Z 再跑 FS"会放大同像素竞争窗口，但仓库内没有并行配置或相关测试，无法进一步判断。

### 5.3 一致的部分（避免夸大差异）

**【已确定】** 当声明与行为一致时，PGL 与 GL 的可观察结果一致：模板先于深度、三分支 op 选择（`9922`）、8 种深度函数（`7879-7901,10016-10025`）、`depth_mask` 门控（`10033,10052`）、无深度缓冲隐式禁用（`10008-10009`）、深度关闭时模板按通过处理（`10057-10060`）、discard 在 late 路径抑制全部写入（`9643-9646`）。头文件注释自称 "canonicaly these happen after the frag shader"（`256-257`）也表明 late 路径就是作者对标 GL 规范顺序的实现。

---

## 6. 程序作者应承担的声明责任

**【已确定，依据源码机制】**

1. **只要 FS 在任何控制流路径上可能执行 `builtins->discard = GL_TRUE` 或写 `builtins->gl_FragDepth`，就必须向 `pglCreateProgram`/`pglCreateFragProgram` 传 `GL_TRUE`。** 这是正确性要求，不是可选优化：传错会产生第 5.2 节差别 B 的两类非法结果（discard 不阻止 Z/Stencil 写；FragDepth 改写被静默忽略）。
2. **FS 两样都不做时应传 `GL_FALSE`** 以获得 early 跳过收益；不确定时传 `GL_TRUE` 是保守正确选择（差别 C：仅性能损失，结果不变）。
3. 声明是**程序级、静态、无条件**的：引擎不随 uniform/绘制调用变化重新判定。若 discard/FragDepth 只在某些 uniform 配置下触发，仍必须声明 `GL_TRUE`——`pointsprites.c` 那种"当前场景无重叠所以无害"的推理（`demos/pointsprites.c:82`）依赖调用环境，不是可维护的正确性依据。
4. 选择 `GL_FALSE` 后，作者需要自己保证 FS 不依赖"discard 回滚深度写"这类 GL 直觉；任何依赖模板缓冲统计（如轮廓/体积光模板法）且 FS 含 discard 的程序，误报都会直接污染模板字节。
5. 在 `PGL_NO_DEPTH_NO_STENCIL` 构建中该标志无输出语义（恒真分支 `10063-10066`），但作者仍应按真实行为声明，以便同一份代码在默认 D24S8 / D16 构建下保持正确。

---

## 7. 保持现有调用兼容的调整边界与判据

约束：`pglCreateProgram` / `pglCreateFragProgram` 的签名与 `glProgram` 结构体被公开 API、`pgl_prog_info`（`4253-4260`）、内置着色器初始化（`18899-18920`）和 demo（`demos/testprimitives.cpp:120,223`）依赖，不能破坏 ABI/调用形态。

### 7.1 可做（不改变任何现有正确程序的输出）

| 调整 | 判据（为什么兼容） | 证据位置 |
|---|---|---|
| 修正文档/注释，明确"误报 `GL_FALSE` 是未定义/不支持行为，引擎不检测"，并修正 `pointsprites.c` 的声明为 `GL_TRUE` | 该 demo 无重叠片元，切换到 late 路径后 Z/Stencil 与颜色输出不变（late 仅改变时机，规则相同） | `253-257`；`demos/pointsprites.c:82-87`；late 路径 `10179-10183` |
| 在 DEBUG 构建增加**可选**诊断（如让引擎在 FS 返回后检查：early 程序却出现 `builtins->discard==GL_TRUE` 或 `gl_FragDepth != 进入时的 z`，触发 `PGL_ASSERT`） | 仅调试构建生效，release（`NDEBUG`/`PGL_UNSAFE`）消除，符合项目"用 assert 而非常驻检查"的规则；正确程序永不触发 | 项目规则见 `AGENTS.md`；early 前可缓存初值的位置 `9635-9636`；assert 用法惯例 `10025,7899` |
| 在不新增 API 参数的前提下，把标志语义文档化为"保守上界"：鼓励宁可 `GL_TRUE` | 漏报已被证明结果等价（差别 C） | `10181` + 初值赋值 `9636,7829,8525` |
| 对 `PGL_NO_DEPTH_NO_STENCIL` 构建在文档中标注标志为 no-op | 源码已是恒真短路 | `10063-10066`（恒真在 `10065`） |

### 7.2 不可做 / 需新 API 才能做（会改变语义或破坏兼容）

| 想法 | 阻碍判据 |
|---|---|
| 引擎自动检测 FS 是否写深度/discard | FS 是不透明 C 函数指针（`3451`），无反射、无字节码，源码层面不可分析；自动检测无实现位点 |
| 让 early 路径在 discard 时"回滚"已写的 Z/Stencil（模拟 GL `early_fragment_tests` 语义） | 回滚需要在 `fragment_processing` 前保存旧值并在 FS 后条件恢复，改动 `9973-10067` 的控制流与所有 5 类光栅化调用点；且与现有 `GL_FALSE` 程序可观察行为不同（属于语义变更，不是纯修复），还会抵消 early 优化的意义 |
| 改变 `GL_FALSE` 含义为"总是 late" | 所有现存程序的性能特征变化；且与文档承诺的 early 优化（`254-257`）相悖 |
| 增加每绘制调用的运行时开关而不改创建签名 | 上下文已有镜像字段 `c->fragdepth_or_discard`（`4033,14733`），技术上可加内部覆盖，但没有公开入口；未经 API 评审属越界改动 |
| 引入遮挡查询以暴露/锁定语义 | 全文件无 query 基础设施，属于新特性而非调整 |

### 7.3 判定一项调整是否安全的统一判据

**【已确定，可由源码复核】** 一项调整保持兼容，当且仅当对全部四种声明/行为组合满足下表（"行为"指 FS 真实是否 discard/写 FragDepth）：

| 声明 | 真实行为 | 当前输出（基线） | 调整后必须保持 |
|---|---|---|---|
| `GL_FALSE` | 都不做 | early，规范等价 | 不变 |
| `GL_TRUE` | 都不做 | late，与 early 结果相同 | 不变（允许时机差异） |
| `GL_TRUE` | discard/写深度 | late，GL 规范顺序 | 不变 |
| `GL_FALSE` | discard/写深度 | **实现定义的偏差行为**（差别 B） | 现有正确程序不依赖此格；调整只能让它更接近 GL 或增加诊断，不得把新约束强加到前三格 |

复核手段：深度链公式（第 4 节 1–6 步）+ `fragment_processing` 单入口（`9973`）+ `draw_fragment` 开关（`10179-10183`）足以离线推算任何组合的缓冲结果；构建矩阵至少要逻辑覆盖默认 D24S8、`PGL_D16`(+`PGL_NO_STENCIL`)、`PGL_NO_DEPTH_NO_STENCIL` 三种配置（makefile 已齐备：`testing/run_tests*.make`），并检查 release 构建中诊断代码被完全消除（项目规则 `AGENTS.md`）。

---

## 8. 证据缺口清单（源码与测试中找不到依据的部分）

1. **【证据不足】没有任何测试覆盖 `fragdepth_or_discard` 误报/漏报**：`testing/` 下无 `gl_FragDepth` 写入用例（检索为空），discard 仅出现在 demo `pointsprites.c`，且该 demo 本身是误报样例而非一致性测试。
2. **【证据不足】多边形偏移使窗口 z 越界后的定点量化行为**（`7778` 的源码自述疑问、`10039` 无钳制）无测试。
3. **【证据不足】非三角形图元的模板前/后面选择**：`stencil_test`/`stencil_op` 内留有 "what about non-triangles, should use front values" 的 TODO（`9877,9912`），点/线的 `gl_FrontFacing` 取值来源没有专门测试锁定。
4. **【证据不足】并行调度下的early 写顺序**：OpenMP 代码被注释（`17352`），无并行测试。
5. **【证据不足】标志的历史设计意图**：仓库为浅历史，`git log -S fragdepth_or_discard` 只返回一次提交，无法从提交信息考证演进理由；唯一的设计旁证是头注释 `253-257` 与 `glIsEnabled` 旁的改名 TODO `14377-14378`（作者曾考虑把成员改名为 `no_early_z` 式语义，说明其定位就是"early-z 开关"）。
