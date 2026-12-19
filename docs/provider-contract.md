# Quirewise Provider 契约（v0.4）

> 状态：冻结
> 规范性来源：`include/quirewise/core/provider.h`、`registry.h`、`api.h`、`io.h`、`report.h`、`repair.h`；本文解释并约束这些头文件的用法。
> 规范词：**必须**、**禁止**、**应当**、**可以**（RFC 2119 语义）。

---

## 1. 定义

一个 provider 是：

1. 一个 `const QwProvider` 静态描述符（编译期常量，生命周期为整个进程）；
2. 一个读函数 `QwProviderReadFn`（`read.run`，可为 `NULL`）；
3. 一个写函数 `QwProviderWriteFn`（`write.run`，可为 `NULL`）。

provider 只依赖 `Quirewise::Core`，**禁止**被 core 反向依赖；core 不包含任何格式逻辑。provider **禁止**持有跨调用的全局可变状态、**禁止**打印/stdout/stderr、**禁止**直接访问文件系统或网络（输入输出只经 `QwSource`/`QwSink`）。

---

## 2. 静态描述符

### 2.1 `QwProvider` 字段

| 字段 | 类型 | 必填 | 约束 |
|---|---|---|---|
| `id` | `const char *` | 是 | 稳定小写标识，`^[a-z][a-z0-9_]*$`；同一组成中唯一 |
| `version` | `const char *` | 是 | provider 契约版本，如 `"1"`；语义变化必须递增 |
| `formats` | `const char *const *` | 是 | 可读取的规范格式 id 列表；`NULL` 当 `read.run == NULL` |
| `format_count` | `size_t` | 是 | 必须与数组长度一致 |
| `extensions` | `const QwExtension *` | 是（可空） | 扩展名 → 格式映射，见 §2.2 |
| `extension_count` | `size_t` | 是 | |
| `read` | `QwProviderReadDesc` | 是 | 只读 provider 时 `run = NULL` |
| `write` | `QwProviderWriteDesc` | 是 | 只写 provider 时 `run = NULL` |
| `limits` | `QwLimits` | 是 | provider 级上限；0 表示使用 core 默认值（`qw_limits_apply_defaults`） |
| `conformance` | `QwProviderConformance` | 是 | 语料目录、oracle 名称、报告路径 |
| `magic` | `const QwMagic *` | 是（可空） | 魔数规则，见 §2.4 |
| `magic_count` | `size_t` | 是 | |

### 2.2 `QwProviderReadDesc`

| 字段 | 类型 | 说明 |
|---|---|---|
| `views` | `uint32_t` | `QW_VIEW_MASK(kind)` 位掩码：该 reader **能够**产出的视图全集（可以一次读产出多个视图） |
| `tier` | `QwTier` | `T1`/`T2`/`T3`，按读取方向评级 |
| `quality` | `QwQuality` | `A`/`B`/`C` |
| `repair_levels` | `uint32_t` | `QW_REPAIR_MASK_R1/R2/R3` 位掩码：支持的修复等级 |
| `run` | `QwProviderReadFn` | 读入口；只写 provider 为 `NULL` |

### 2.3 `QwProviderWriteDesc`

| 字段 | 类型 | 说明 |
|---|---|---|
| `targets` | `const char *const *` | 可写出的规范目标格式 id 列表 |
| `target_count` | `size_t` | |
| `accepts` | `uint32_t` | `QW_VIEW_MASK`：writer **能够消费**的视图（不等于目标格式的“原生视图”） |
| `native_views` | `uint32_t` | 目标格式原生视图集合；转换选视图时优先（见 `CONVERSION_MATRIX.md` §3） |
| `preserves` | `uint32_t` | `QwLossFeature` 位掩码：writer **声明能保留**的 feature；必须是真实能力 |
| `tier` | `QwTier` | 按写入方向评级 |
| `quality` | `QwQuality` | |
| `run` | `QwProviderWriteFn` | 写入口；只读 provider 为 `NULL` |

`accepts`/`preserves` 声明是**认证承诺**：conformance 会用“源 feature 集 × 目标 re-read feature 集”验证声明；虚报、漏报都视为 provider 缺陷。

### 2.4 `QwExtension` 与 `QwMagic`

```c
typedef struct QwExtension { const char *extension; const char *format; } QwExtension;
typedef struct QwMagic {
    const uint8_t *bytes; size_t length; size_t offset;
    const char *format; int confidence;
} QwMagic;
```

- 扩展名**必须**以 `.` 开头、小写（`.pdf`）；匹配为大小写不敏感；`format` 为规范格式 id。同一扩展名在同一组成中**禁止**映射到多个格式（registry 取首个注册者，conformance 报冲突）。
- magic 规则：从源偏移 `offset` 起匹配 `bytes`（`length` 字节），`confidence` 取 1..100；检测在**所有已注册规则的最高 confidence** 上取匹配者（并列取先注册者）。
- magic 字节**必须**是编译期常量（**禁止**运行时生成），且必须足以证明格式身份；模糊前缀**应当**降低 confidence。
- 扩展名与 magic 都只是**提示**；格式身份以 magic 为准，扩展名永不覆盖 magic（`registry.h`）。

### 2.5 `QwProviderConformance`

| 字段 | 说明 |
|---|---|
| `corpus` | 逻辑语料引用 `corpus/<owner-repo>/<name>@<version>`（如 `corpus/quirewise-pdf/pdf@1.0`），由 CLI 语料锁解析；可 `NULL` |
| `oracle` | 外部 oracle 名称数组（如 `{"pypdf", "mutool", "verapdf"}`），可 `NULL` |
| `report` | conformance 报告路径 `reports/<owner-repo>/<name>.json`（如 `reports/quirewise-pdf/pdf.json`），可 `NULL` |

**语料与报告引用约定（Core 0.17 起）。** 语料文件由所属功能仓唯一维护；清单规范为 `schema/corpus-manifest.schema.json`，IR 与 Provider 规范为 `schema/ir-v1.schema.json`、`schema/provider-descriptor.schema.json`。`corpus` 是逻辑引用而非文件系统路径：目录、版本、SHA-256 与归属仓记录在 `quirewise-cli` 的 `tests/conformance/corpus.lock.json`；`report` 由 CLI 集成运行器生成到 `reports/<owner-repo>/<name>.json`。provider 与库代码不得自行拼接语料目录或依赖兄弟仓路径。映射规则：`<owner-repo>` 为语料的归属仓（如 `quirewise-pdf`、`quirewise-office`、`quirewise-image`、`quirewise-txt`），`<name>` 为该仓内语料组名；同一仓内多个格式可以共享一个组（例如 `image` 组覆盖多数图像格式）。

### 2.6 `QwLimits`

```c
typedef struct QwLimits {
    size_t struct_size;
    uint64_t max_bytes;        /* 默认 1 GiB */
    uint64_t max_pages;        /* 默认 100000 */
    uint64_t max_blocks;       /* 默认 10000000 */
    uint64_t max_depth;        /* 默认 256 */
    uint64_t max_inflate_ratio;/* 默认 200:1 */
    uint64_t max_memory;       /* 默认 1 GiB */
} QwLimits;
```

- 所有 options/limits 结构体首字段**必须**是 `struct_size`；调用者用 `qw_limits_init()`/`qw_*_options_init()` 初始化，**禁止**手工 memset 后跳过 init。
- provider 描述符里的 `limits` 是**上限**：provider 声明它不接受的更大输入；实际生效值取 core 默认、调用者 options 与 provider 声明三者的最小值（provider 在 read/write 中负责执行）。
- `0` 表示“使用冻结默认”，不是“无限制”。**禁止**把 0 解释为无限制。

### 2.7 `QwPathReadDesc`（v0.5）

多文件页面容器（PDG 书目录、PDZ + `inforule.dat` sidecar）通过**独立的路径读取
注册表**扩展 provider，不改变 `QwProvider` 布局：

```c
typedef struct QwPathReadDesc {
    const char *provider_id;      /* 绑定到已注册的 provider */
    const char *const *formats;   /* path reader 接受的格式 id */
    size_t format_count;
    uint32_t views;               /* QW_VIEW_MASK(...) */
    QwTier tier;
    QwQuality quality;
    uint32_t repair_levels;
    int (*probe)(const char *utf8_path);   /* 可空 */
    QwProviderPathReadFn run;     /* (provider, path, options, builder, report) */
} QwPathReadDesc;
```

规则：

- `qw_registry_register_path_reader()` 按 `provider_id` 去重；每个 provider 至多一个
  path reader；
- 目录读取只允许**非递归**的显式文件集合；不得跟随符号链接目录；
- 页序必须确定；无法确定时用数字序并产生 warning；
- 单页失败不得中断整本，除非全部失败；`metadata.page_count` 必须等于实际产出的页数；
- 文档 id 由目录内容（排序后的文件名字节 + 每个文件 SHA-256 + 总字节数）决定；
- `--providers` 增加 `read_path` 字段；无 path reader 的 provider 为 `null`；
- 目录读取同样受 `QwLimits`（`max_bytes`、`max_pages`）约束，超限返回 `RESOURCE`。

---

## 3. 生成的能力描述 JSON

`qw_registry_describe_json(QwBuffer *out, QwError *error)` 从已注册描述符生成能力矩阵 JSON（`schema_version: "1.0"`），是**发布支持矩阵的唯一来源**。字段映射：

| JSON | 来源 |
|---|---|
| `providers[].id` / `version` | `QwProvider.id` / `version` |
| `providers[].formats` | `formats` |
| `providers[].extensions` | `extensions[]` 展开为 `{"extension", "format"}` 对象数组 |
| `providers[].read.views` | `read.views` 展开为视图名数组（flow、fixed、presentation、sheet 顺序） |
| `providers[].read.tier` / `quality` | `read.tier` / `read.quality` 的名字（`T1`/`A`） |
| `providers[].read.repair` | `read.repair_levels` 展开为 `R1`/`R2`/`R3` |
| `providers[].write.targets` | `write.targets` |
| `providers[].write.accepts` | `write.accepts` 展开 |
| `providers[].write.native_views` | `write.native_views` 展开 |
| `providers[].write.preserves` | `write.preserves` 展开为 feature 名数组 |
| `providers[].write.tier` / `quality` | 同上 |
| `providers[].limits` | 六个字段全部输出：`max_bytes`、`max_pages`、`max_blocks`、`max_depth`、`max_inflate_ratio`、`max_memory` |
| `providers[].magic` | `magic[]` 展开为 `{"format", "offset", "length", "confidence", "hex"}` |
| `providers[].conformance.corpus` / `oracle` / `report` | 对应字段 |

JSON Schema：`schema/provider-descriptor.schema.json`。

**实现状态（已补齐）**：`src/registry.c` 的 `qw_registry_describe_json()` 已输出上表全部字段（`native_views`、`magic`、扩展名→格式对象、六个 limits 字段）。发布矩阵可以完整表达视图偏好与魔数信息。

---

## 4. 读函数义务

签名（`provider.h`）：

```c
typedef int (*QwProviderReadFn)(const QwProvider *provider, QwSource *source,
                                const struct QwReadOptions *options,
                                QwDocumentBuilder *builder, QwReport *report);
```

### 4.1 必须（MUST）

1. 只通过 `source->read/seek/tell/size` 读取输入；**禁止**打开文件、访问网络、读取环境变量或依赖当前工作目录。
2. 通过 `builder` 构建 Document；所有存入结构体的指针**必须**来自 `qw_document_builder_arena()`（复制语义见 `IR_V1_SPEC.md` §12.4）。
3. 用 `report` 报告 warnings、losses、error 与 repair actions；返回 `QW_OK`(0) 或 `QwStatus` 负值。
4. 执行 `options->limits`：`max_bytes`、`max_pages`、`max_blocks`、`max_depth`、`max_inflate_ratio`、`max_memory` 超限返回 `QW_STATUS_ERR_RESOURCE_LIMIT`，**禁止**崩溃、静默截断或继续。
5. 在页/记录/块边界与 I/O 边界检查取消：`options->cancel != NULL` 时轮询，非 0 返回 `QW_STATUS_ERR_CANCELLED` 并清理临时资源（core 的 guarded source 也会检查；provider 自身的 CPU 循环同样必须检查）。
6. 尊重 `options->password`：加密输入无密码或密码错误返回 `QW_STATUS_ERR_SECURITY`（`<domain>/password_required`、`<domain>/password_incorrect`）；**禁止**暴力破解、字典攻击或绕过。
7. 尊重 `options->page_first/page_last/has_page_range`：支持则只读该范围；不支持就返回 `QW_STATUS_ERR_UNSUPPORTED`（`<domain>/page_range_unsupported`），**禁止**静默忽略。
8. 尊重 `options->repair_level`：按 `read.repair_levels` 执行（见 `REPAIR_SPEC.md`）；不支持的等级由 core 降级并写 warning，provider **禁止**自行降级却不报告。
9. 用 `qw_document_builder_set_source()` 设置规范格式 id、实际字节数、可选 `source_path`；用 `qw_document_builder_add_provenance_range()` 声明消费的字节区间。
10. 产出 `read.views` 声明的视图子集；**应当**尽量同时产出可派生的附加视图（如 PDF 的 fixed + flow、PPTX 的 presentation + fixed、XLSX 的 sheet + fixed），以支持视图兼容转换。
11. 对输入做完整解析时**必须**先确认格式身份（core 已完成 magic/hint 检测并把结果写入文档 source）；reader 可对结构做二次校验，校验失败返回 `QW_STATUS_ERR_FORMAT` 或 `QW_STATUS_ERR_DECODE`。
12. 输出确定性：同一输入 + 同一选项产生相同视图顺序、ID、warning/loss 顺序；**禁止**输出时间戳、随机值、指针值、哈希表遍历顺序。

### 4.2 禁止（MUST NOT）

- 禁止 `printf`/`fprintf(stderr)`/`abort`/`exit`/断言崩溃；所有诊断进 `report`。
- 禁止把失败伪装为成功（**禁止**返回 `QW_OK` 同时留下无法解释的内容缺失）。
- 禁止伪造内容：无 OCR、无 ML/视觉猜测、无“补全”缺失文本；无法恢复的内容写入 loss/repair 记录。
- 禁止读取 `source_path` 扩展名决定解析路径（格式身份已由 core 决定）。
- 禁止修改 `provider` 描述符、全局注册表或进程状态。
- 禁止绕过 limits 分配无界内存；膨胀型解析器**必须**在解压/展开时检查 `max_inflate_ratio`。

### 4.3 允许（MAY）

- 用 `qw_document_builder_add_warning()/add_loss()` 直接写文档（core 会在 finish 时与 report 合并）——但**应当**优先写 `report`，保持“文档与报告一致”。
- 在 `qw_read` 已设置 provenance 后补充 `confidence`（保持 id/version/options_hash 不变）。
- 对同一 feature 合并多条 loss 为最高 severity（减少噪声）。

---

## 5. 写函数义务

签名（`provider.h`）：

```c
typedef int (*QwProviderWriteFn)(const QwProvider *provider,
                                 const QwDocument *document,
                                 const struct QwWriteOptions *options,
                                 QwSink *sink, QwReport *report);
```

### 5.1 必须

1. 只通过 `sink->write()`（或 `qw_sink_write_all()`）输出；**禁止**打开文件、访问网络、直接写 stdout。
2. 只读访问 `document`；**禁止**修改或释放文档。
3. 使用 core 已选定的视图（`options->view` 是 `QwViewKind` 有效值，由 core 校验过 accepts/存在性）；按该视图投影输出。
4. 尊重 `options->overwrite`：writer 不负责覆盖策略（由 `qw_sink_file` 执行），但**禁止**自行删除/重命名目标。
5. 为自身投影造成的任何内容/结构损失写 `qw_report_add_loss()`；`preserves` 声明必须覆盖真实保留能力，且**必须**是 `preserves` 的超集行为（声明不保留但实际保留是安全的；声明保留但丢失是缺陷）。
6. 对 `options->profile`：支持则按 profile 写出（如 PDF/A-2b）；不支持返回 `QW_STATUS_ERR_UNSUPPORTED`（`<domain>/profile_unsupported`）；profile **不是** T1 认证门槛。
7. 执行 `options->limits`（尤其输出字节预算）；超限返回 `RESOURCE_LIMIT`。
8. 在 I/O 边界检查 `options->cancel`；取消返回 `CANCELLED`，已写字节由调用方丢弃（原子 sink 语义）。
9. 输出确定性：同一文档 + 同一选项 → 同一字节流；对象/属性/页顺序稳定；**禁止**写入当前时间、随机 ID、UUID；如需文件 ID（如 PDF `/ID`），**必须**从内容哈希确定性派生。
10. 失败时返回非 0 状态并在 `report` 中设置 `QwError`；**禁止**留下“看起来成功”的半成品（原子性由 `qw_sink_file` 保证，调用方负责 `qw_sink_close` 并检查结果）。

### 5.2 禁止

- 禁止读取文档以外的输入（无网络字体、无外部资源、无环境依赖）。
- 禁止在 writer 内做格式识别或 provider 查找。
- 禁止“猜测式”补全（如自动把缺失字体替换成任意字体而不声明 style/layout loss）。
- 禁止把 writer 的私有日志写进输出或 stdout。

---

## 6. 静态注册与组合根

- 注册入口：`qw_registry_register(const QwProvider *, QwError *)`，由**组合根**（CLI、应用或库消费者）在开始读写前调用。provider **禁止**自我注册（构造函数/`__attribute__((constructor))` 等）。
- 每个 provider 包导出两个符号（参考 `quirewise-txt/include/quirewise/txt/txt.h`）：

```c
QW_API const QwProvider *quirewise_<family>_provider(void);
QW_API int quirewise_<family>_register(QwError *error);
```

- 注册幂等：同一 provider 指针或同一 `id` 重复注册为 no-op；注册表上限为 128 个 provider（`registry.c` 内部常量），超限返回 `registry/full`（`RESOURCE_LIMIT`）。
- v0.4 **禁止**动态加载/DLopen/运行时插件；插件 ABI 留到 1.0 再议（ADR-0003）。
- 同一格式的读、同一目标的写由**首个注册**的 provider 提供；组成中若出现重复格式/目标，conformance 必须报冲突。发布构建的 provider 集合由 CMake 编译开关决定，`--list-providers` 展示已编译列表。

---

## 7. 检测优先级

格式识别（`qw_registry_detect`，`registry.c`）的唯一规则链：

1. **magic**：读取所有已注册 magic 规则所需的最大前缀（`offset + length` 的最大值），匹配 confidence 最高者；并列取先注册者。
2. **显式格式提示**：magic 未命中时，`qw_read` 使用 `options->format_hint` 继续，并写 warning `read/format_from_hint`（location = hint 值）。
3. **扩展名提示**：core **不**读路径扩展名；CLI/调用方可用 `qw_registry_format_from_extension()` 从路径得到候选格式并作为 `format_hint` 传入。扩展名永不覆盖 magic。
4. 以上都失败：`QW_STATUS_ERR_FORMAT` + `detect/no_match`（或无 magic 规则时 `detect/no_providers`）；若 hint 指向的格式无 reader，则 `read/unsupported_format`（`UNSUPPORTED`）。

**与任务书表述的差异**：任务书写作“magic confidence > extension hint > explicit format hint”；按头文件与实现，**显式 `--format` 提示优先于扩展名提示**（显式 hint 直接进入 `format_hint`，扩展名只是构造 hint 的来源），且两者都低于 magic。以本节为准。

优先级的可观察后果：文件内容与扩展名不一致时按内容处理；无法识别内容时按显式 hint 处理；两者都没有则报 `FORMAT`。provider **禁止**在解析中重新引入基于扩展名的分支。

---

## 8. 能力矩阵生成

- 已发布支持矩阵 = `qw_registry_describe_json()` 输出 + conformance 报告（tier/quality 由 conformance 失败触发降档，不由人手写）。
- **禁止**仓库中出现手写的“支持/不支持/部分支持”三态表；`tests/conformance/CONVERSION_MATRIX.md` 是规范性契约表，不是用户手册的支持矩阵。
- 文档生成链：conformance runner 读取全部描述符 JSON → 与 conformance 结果合并 → 生成 `capability-matrix` 文档与 `provider-descriptor.json` 归档；任何手改生成物视为发布缺陷。
- tier/quality 的降档规则：conformance 失败必须导致矩阵中的声明降档或标记失败，**禁止**保留“T1/A”但隐藏失败。

---

## 9. T1 义务清单

T1 provider 除 §4/§5 外，必须逐项满足；conformance 按此表出具证据。

### 9.1 通用

- [ ] 描述符 `id/version/tier/quality/views/accepts/native_views/preserves/limits/conformance` 完整且与实现一致。
- [ ] `read.views` 覆盖所有声明产出的视图；`write.accepts` 覆盖所有可消费视图。
- [ ] 零全局可变状态；同一进程内并发读写不同文档无数据竞争（TSan/人工审查）。
- [ ] 无 stdout/stderr 输出；所有诊断经 `QwReport`。
- [ ] 确定性：双跑字节一致（IR JSON 与目标写出均验证）。
- [ ] 资源上限：逐项构造超限输入，返回 `RESOURCE_LIMIT` 且不崩溃、不超时、不泄漏。
- [ ] 取消：在页/块边界触发 cancel，返回 `CANCELLED`，无泄漏。
- [ ] 错误分类：所有失败路径返回正确 `QwStatus`/`QwError`（`domain/reason`），location/remediation 合理。
- [ ] 无未声明 content loss：conformance 对比源 feature 集与目标 re-read feature 集。

### 9.2 读（T1 认证源）

- [ ] 语料包含各语法族与边界样本；通过率达冻结阈值（见 `docs/corpus-policy.md` 的阈值说明）。
- [ ] 文本准确率（born-digital CER/WER）、block IoU、阅读顺序、表格单元格、元数据准确率达阈值。
- [ ] provenance：reader id/version/options_hash 正确，字节区间可复核。
- [ ] R1/R2 修复矩阵通过；R3 结果显式标记（`REPAIR_SPEC.md`）。
- [ ] fuzz：读路径无崩溃/泄漏/超时（sanitizer 清洁）。
- [ ] 视图产出：对同一输入产出的视图集合稳定；附加视图（如 PDF 的 flow）与主视图内容一致。

### 9.3 写（T1 认证目标）

- [ ] 外部 oracle 解析成功率 100%（核心 oracle 至少含一个非本仓库实现）。
- [ ] 往返：read → write → read 的视图比较达阈值；重复写字节一致。
- [ ] `preserves` 与实测一致；所有丢失 feature 均有 loss 条目。
- [ ] 输出合法、原子（失败不留半成品、不覆盖未授权目标）。
- [ ] 视觉 diff / 版式近似达阈值（PDF 类目标）。
- [ ] 损坏文档不导致 writer 崩溃或产生非法输出。
- [ ] fuzz：写路径（含 IR→write 的畸形 IR）无崩溃/泄漏/超时。

### 9.4 文档与证据

- [ ] 生成的能力矩阵包含该 provider 且与描述符/报告一致。
- [ ] conformance 报告归档（`reports/<owner-repo>/<name>.json`），含 oracle 版本、语料版本、阈值结果。
- [ ] 已知限制写入报告并由矩阵生成器展示；**禁止**在别处维护手写限制表。

---

## 10. 线程与重入

- provider 的 read/write 函数**必须**可重入：不写全局变量、不缓存跨调用状态（只读静态常量除外）。
- 同一 `QwDocument` 可被多个线程并发只读、并发写出到不同 sink；builder 只在单线程使用。
- 注册表在注册完成后只读；**禁止**在 read/write 期间注册/清空 provider。
- 不承诺跨进程共享文档或 arena。
