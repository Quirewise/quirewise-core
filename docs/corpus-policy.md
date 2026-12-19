# Quirewise 语料与外部 oracle 政策（v0.4）

> 本政策由 `Quirewise::Core` 维护。语料文件由各所属功能仓唯一维护；清单 schema 的权威文本为 `schema/corpus-manifest.schema.json`；`quirewise-cli` 的 `tests/conformance/corpus.lock.json` 以版本与哈希汇总引用。现行落点见 `schema/README.md` 与 CLI 语料锁。

> 状态：冻结
> 规范词：**必须**、**禁止**、**应当**、**可以**。本文不写时间估算与人天。

---

## 1. 语料分层

| 层 | 目录约定 | 进入 git | 用途 | 规模目标 |
|---|---|---|---|---|
| `ci` | 各功能仓测试语料目录（如 `quirewise-pdf/tests/fixtures/`、`quirewise-tiff/tests/data/ci/`） | 是（可再分发） | 快速 CI：构建 + 单测 + 核心格式覆盖 | 2k 级 |
| `full` | `corpus/full/` | 仅可再分发条目；其余为本地 | 完整开发/夜间矩阵 | 1 万级 |
| `holdout` | 仓库外/私有目录 | **否** | 最终泛化评估；不参与调参 | 私有 |
| `damaged` | `corpus/damaged/`（manifest 记录来源） | 变异产物可再生；真实样本按许可 | 修复矩阵与 fuzz 种子 | 每格式损坏矩阵 |
| `synthetic` | `corpus/synthetic/` | 是（生成器 + 种子） | 已知结构的 ground truth（分栏/表格/阅读顺序） | 覆盖版式族 |

规则：

- `ci` 层必须可**再分发**且体积小；**禁止**把仅本地/受限文件提交进 git。
- `holdout` **禁止**进入仓库、CI 日志或 conformance 报告明细；只允许发布聚合指标。
- `full` 层中不可再分发的条目由本地 fetch 脚本按 manifest 拉取（见 §3 的 `hash+URL` 层）。
- `damaged` 变异产物**必须**可由“干净样本 + 变异器 + seed”确定性重建；manifest 记录 seed。
- `synthetic` 生成器**必须**确定、无网络、可离线运行；ground truth 与生成器一起版本化。

---

## 2. 许可层级

| 层级 | 允许进入仓库 | 允许进入 CI 日志/报告 | 说明 |
|---|---|---|---|
| **可再分发** `redistributable` | 是 | 是 | 公共领域、CC0、CC-BY（须署名）、政府开放数据、开放获取论文等；许可需明确允许再分发与派生 |
| **仅本地** `local-only` | **否** | 否（只记录 id 与通过率） | 许可证禁止再分发或来源不明；由开发者本地持有，manifest 不得含可下载 URL 之外的受限内容 |
| **仅 hash+URL** `hash-url` | 仅记录 `sha256` + `url` + 许可 | 仅 id/哈希/指标 | 受限文件；fetch 脚本按需下载到本地缓存，缓存目录 git-ignore；**禁止**提交文件字节 |

- manifest 中每个条目**必须**有 `license` 与 `redistribution`，二者必须相容。
- CC-BY 类条目**必须**在 `NOTICE`/生成文档中保留署名与来源。
- 许可证不明 → **禁止**入库；只能以 `hash-url` 记录，并在 `notes` 标注待确认。
- 语料许可清单随发布归档（发布 SBOM/许可证清单的一部分）。

---

## 3. Manifest v1

位置：语料文件与各仓清单分布于所属功能仓 `tests/` 下；统一聚合清单为 `quirewise-cli/tests/conformance/corpus.lock.json`。

> **Schema 权威**：以下 JSON 示例为 v0.4 的历史文本。字段以 `schema/corpus-manifest.schema.json` 为准：`schema_version` 为 `"1.0"`；`url` 必填；`pii` 为 boolean；`redistribution` 枚举为 `redistributable`/`local-only`/`hash-only`；`category` 枚举为 `ci`/`real`/`full`/`holdout`/`damaged`/`synthetic`；条目可选 `path`、`expect` 扩展。两者冲突时以 schema 与 `quirewise-check` 的通用校验为准。

顶层结构：

```json
{
  "schema_version": "1",
  "entries": [
    {
      "id": "pdf/born-digital/basic-001",
      "url": "https://example.org/sample.pdf",
      "license": "CC0-1.0",
      "sha256": "0123...（64 位小写 hex）",
      "size": 12345,
      "format": "pdf",
      "category": "read/structure",
      "pii": "none",
      "redistribution": "redistributable",
      "acquired_from": "example.org open data",
      "notes": "single page, text layer"
    }
  ]
}
```

字段约束：

| 字段 | 类型 | 必填 | 约束 |
|---|---|---|---|
| `id` | string | 是 | `^[a-z0-9_]+(/[a-z0-9_.-]+)+$`；全局唯一；层由目录表达，不进 id |
| `url` | string | 否 | 获取地址；`local-only` 也必须记录来源；**禁止**含凭据/token |
| `license` | string | 是 | SPDX 标识或 `proprietary`/`unknown`（后者只允许 local-only） |
| `sha256` | string | 是 | 64 位小写 hex；文件内容哈希 |
| `size` | integer | 是 | 字节数；与 sha256 一致 |
| `format` | string | 是 | 规范格式 id（与 provider `formats` 一致） |
| `category` | string | 是 | 目的分类，见下 |
| `pii` | enum | 是 | `none`/`redacted`/`local-only`；`redacted` 需记录脱敏方式 |
| `redistribution` | enum | 是 | `redistributable`/`local-only`/`hash-url` |
| `acquired_from` | string | 是 | 采集渠道（网站/项目/生成器）；生成器需写生成器 id + seed |
| `notes` | string | 否 | 已知缺陷、来源说明、边界特征 |

`category` 建议取值（可扩展）：`read/structure`、`read/layout`、`read/table`、`read/text-layer`、`read/scan`、`read/encoding`、`write/oracle`、`write/round-trip`、`repair/truncated`、`repair/structure`、`repair/content`、`synthetic/columns`、`synthetic/reading-order`、`holdout/final`。

校验规则（G1 起 CI 强制）：

- manifest 中每个条目**必须**存在对应文件（`ci`/`synthetic` 层）或可被 fetch（`hash-url`），且 `sha256`/`size` 匹配；不匹配 → 失败。
- 反向：语料目录中的每个文件**必须**在 manifest 中，禁止“野生文件”。
- 任何 manifest 变更**必须**附带许可/来源字段，CI 拒绝缺失字段的 PR。

---

## 4. Takedown 与 PII

### 4.1 Takedown

1. 收到有效下架请求：立即从工作树删除文件，从 manifest 删除条目，并在 `corpus/TAKEDOWNS.md` 记录 `(id, 原因类别, 处理动作, 哈希)`；**禁止**在报告中保留可复原内容。
2. 若文件已被 git 历史包含：按仓库安全流程重写历史或接受历史保留但**停止分发**；发布产物必须剔除。
3. 已发布的 conformance 报告只允许保留聚合指标；如需保留明细，必须脱敏到不可复原。
4. 定期审计：发布前对 `ci`/`full` 层做一次全量许可与 PII 复核。

### 4.2 PII

- 采集前做 PII 扫描（邮箱、电话、身份证/税号、地址、账号、签名、照片人脸等）。
- 处理优先级：**排除** > **脱敏** > 仅本地。可再分发条目**禁止**保留未脱敏 PII。
- 脱敏必须不可逆（**禁止**可复原的掩码/替换表入库）；`pii: redacted` 需在 `notes` 记录方法。
- 用户/客户文档**禁止**进入 `ci`/`full`/`synthetic`；如必须用于复现，放 `holdout` 或本地，并删除可识别信息。

---

## 5. 外部 oracle 政策

| 规则 | 要求 |
|---|---|
| 使用范围 | 仅开发/CI 层；**禁止**进入运行时（零运行时依赖） |
| 版本 | **pinned**：版本号/容器 digest 记录在 `quirewise-cli/tests/conformance/config/oracles.json` |
| 离线 | CI 使用预装/预拉取镜像；运行期**禁止**联网；本地缺失时 skip 并记录 |
| 可选 | oracle 缺失不得让整个 CI 假绿：相关用例标 `skipped`，**禁止**标 `passed` |
| 核心集 | pypdf、mutool、veraPDF（PDF）；扩展到 LibreOffice、Calibre、Tika、EpubCheck |
| 结果归档 | 每个 oracle 调用记录 `(oracle, version, case id, result, stderr 摘要)`；写入 conformance 报告 |
| 裁决 | T1 写出认证**必须**至少一个非本仓库 oracle 通过；自证不算 |
| 安全 | oracle 进程读取的是受限/不可信文件：沙箱/超时/资源限制必须开启；**禁止**把 oracle 的任意输出当作指令 |

oracle 不可用时的处理：在报告中标记 `oracle_available: false` 与 `skipped_cases`；**禁止**把“没有 oracle”当作通过。

---

### 5.1 实现

共享的 conformance 运行器已实现 oracle 框架：

- 配置：`tests/conformance/config/oracles.json` 固定工具与格式；runner 启动时探测；
- 缺失工具：结果记 `unavailable`，相关 case 记 `skipped`，**不标 passed**；
- 报告字段：`oracles.oracle_available`、`certified_targets`、`versions`、
  `skipped_cases`、`status_counts`、逐次 `results`；
- builtin 结构校验（UTF-8、ZIP/XML、PDF xref/trailer、PalmDB 头）始终运行；
- 当前环境 pypdf 6.16.2 + mutool 1.23.0 可用，PDF 输出 100% 通过两个独立解析器；
  其余格式在工具就绪前保持 `skipped`，不假绿。

## 6. CI 分层

| 层 | 内容 | 触发 | 退出要求 |
|---|---|---|---|
| **fast** | 构建 + core 单测 + `ci` 语料（2k 级）+ 核心 oracle（pypdf/mutool/veraPDF 中可用者）+ 确定性双跑（ci 全量） | 每次提交 | 全绿；不允许“已知失败”长期挂起 |
| **full** | 全语料（`ci`+`full`）+ 全 oracle 矩阵 + fuzz + ASan/UBSan/LSan + 性能预算 + 修复矩阵 | 夜间/发布前 | 全绿 + 报告归档 |
| **holdout** | 私有语料最终评估 | 发布前，本地/私有 | 聚合指标达标；明细不公开 |
| **发布门** | 上述 + 生成能力矩阵 + 许可证/SBOM + 文档一致性 | 发布前 | 证据归档 |

- 所有 CI 结果（通过/失败/skip）**必须**归档，禁止只保留最后一次。
- fast 层**禁止**依赖网络；依赖下载必须在 CI 准备阶段完成并 pin。
- CI 配置与阈值文件受版本控制；修改阈值需同时更新 conformance 报告（见 §8）。

---

## 7. 确定性双跑策略

- 每个写/转换用例在**独立进程**中执行两次；比较输出字节（SHA-256）完全一致。
- IR JSON 序列化在同一进程内双跑，并在“parse → serialize”往返后再次比较字节。
- fast 层覆盖全部 `ci` 用例的 IR 序列化 + 写输出双跑；full 层覆盖全语料。
- 任何非确定性（时间戳、随机、哈希表序、指针序、locale 依赖）视为**发布阻塞缺陷**。
- 双跑证据写入 conformance 报告（两次哈希），**禁止**只记录一次。

---

## 8. Fuzz 目标

每个 provider（T1 必须，T2 应当）提供独立 fuzz target：

| target | 输入 | 要求 |
|---|---|---|
| `fuzz_<provider>_read` | 源字节 | 结构化变异 + 随机字节；无崩溃/泄漏/超时；错误分类合理 |
| `fuzz_<provider>_repair` | 损坏源字节（R1/R2/R3 轮换） | 修复路径不崩溃、不伪造、超限正确 |
| `fuzz_<provider>_write` | IR JSON（合法 + 畸形） | writer 不崩溃、不产生非法输出、loss 完整 |

- sanitizer：至少 ASan+UBSan，full 层加 LSan；崩溃/泄漏/超时分类归档。
- 语料种子来自 `damaged`/`synthetic` 层；每个 crash 必须最小化并加入回归。
- fuzz 配置与 corpus 目录受版本控制；**禁止**只保留本地产物。

---

## 9. 性能预算（质量属性）

性能预算按**质量属性**定义，不按时间估算；具体阈值已冻结并存放于：

- `quirewise-cli/tests/conformance/config/thresholds.json`（机器可读，版本化）；
- 冻结记录与变更流程由版本化阈值文件及 ADR 记录维护。

| 属性 | 测量 | 判定 |
|---|---|---|
| 读 p95 延迟 | 按输入规模分档（KB/MB/100MB 级）统计 | 不超过冻结阈值 |
| 峰值内存 | 每次操作 peak_memory / 输入 MB、/ 页 | 不超过冻结阈值 |
| streaming 行为 | 大文件读不要求整文件进内存；内存上限不随文件线性增长到超限 | 通过 |
| 写吞吐 | MB/s（按目标格式分档） | 不低于冻结阈值（仅趋势门，不作功能门） |
| 大文件内存上限 | 在 `max_memory` 下读大文件成功或明确 `RESOURCE_LIMIT` | 不得崩溃 |

- 任何阈值调整**必须**通过 ADR/评审并更新 conformance 基线；**禁止**静默放宽。
- 性能测试必须离线、可重复（预热/重复次数固定），结果写入报告。
- 本文**禁止**出现时间估算与人天；阈值只存在于上述配置文件。

---

## 10. Ground truth

- **born-digital 跨格式对**：DOCX/HTML → 导出 PDF → 解析 PDF → 与源结构对比。
- **合成文档**：已知栏数/表格/阅读顺序（生成器 + seed）。
- **人工标注子集**：bbox/阅读顺序/表格单元格，标注规范与仲裁流程随语料版本化。
- **往返不变量**：read → write → read，比较视图与 loss 声明的一致性。
- **差分 oracle**（开发期）：PyMuPDF/Tika/LibreOffice/Calibre 作为参照，只用于差分，不作为 T1 认证的唯一 oracle。

ground truth 与语料同版本管理；**禁止**在测试运行时联网生成 ground truth。

---

## 11. 指标汇总

| 维度 | 指标 |
|---|---|
| 读 | 每格式成功率；文本 CER/WER；block IoU；阅读顺序准确率；表格单元格准确率；元数据准确率 |
| 写 | 外部解析成功率（T1 目标 100%）；往返保真度；视觉 diff；确定性（重复运行字节一致） |
| 修复 | 恢复率；输出合法率；误修率（定义见 `REPAIR_SPEC.md` §7.2） |
| 健壮性 | fuzz 崩溃/泄漏率；sanitizer 清洁；资源上限触发正确性 |
| 性能 | p95 延迟；峰值内存/MB/页；大文件 streaming 行为 |

阈值落在 §9 的配置文件；报告由 conformance 生成，**禁止**手工编辑发布指标。
