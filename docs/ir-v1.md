# Quirewise Document IR v1 规范

> 状态：G0 冻结（规范文本，待评审签署）
> 适用范围：`Quirewise::Core` 公共 IR 契约（`libraries/quirewise-core/include/quirewise/core/*.h`）
> 规范性来源：头文件与 `src/json_write.c` 是实现级权威；本文与头文件冲突时以头文件为准，并在 §16 记录偏差。
> 规范词：**必须**、**禁止**、**应当**、**可以** 按 RFC 2119 语义解释。

---

## 1. 范围

本文规定 Document IR v1 的 C 内存模型、四个视图、ID 与 provenance、warning/loss 模型、所有权与生存期，以及规范 JSON 序列化形式。

- IR 是 v0.4 的唯一文档枢纽：读产出视图，写消费视图，转换是视图兼容投影，修复是读模式。
- 本文**不**规定任何具体格式的读写行为（见 `PROVIDER_CONTRACT.md`、`CONVERSION_MATRIX.md`）。
- 版本常量为 `QW_IR_SCHEMA_VERSION "1.0"`、`QW_IR_JSON_FORMAT "json"`（`ir.h`、`serialize.h`）。

---

## 2. 信封

`QwDocument` 为不透明句柄（`base.h`）；内容只通过只读访问器读取。信封成员及规范键序：

| 序号 | 成员 | C 视图 | JSON 键 | 必填 | 说明 |
|---|---|---|---|---|---|
| 1 | schema_version | `qw_document_schema_version()` | `schema_version` | 是 | 恒为 `"1.0"` |
| 2 | id | `qw_document_id()` | `id` | 是 | `sha256:<64 hex>`，见 §9 |
| 3 | source | `qw_document_source()` → `QwSourceInfo` | `source` | 是 | 格式、大小、可选路径与源哈希 |
| 4 | metadata | `qw_document_metadata()` → `QwMetadata` | `metadata` | 否 | 仅当至少一个字段存在时序列化 |
| 5 | views | `qw_document_flow/fixed/presentation/sheet()` | `views` | 是 | 对象；可含 0..4 个视图键 |
| 6 | links | `qw_document_links()` | `links` | 是 | 数组，可为空 |
| 7 | provenance | `qw_document_provenance()` | `provenance` | 否 | 仅当 `reader_id` 存在时序列化 |
| 8 | warnings | `qw_document_warnings()` | `warnings` | 是 | 数组，可为空 |
| 9 | losses | `qw_document_losses()` | `losses` | 是 | 数组，可为空 |

视图存在性：`qw_document_view_mask()` 返回 `QW_VIEW_MASK(QwViewKind)` 位掩码；`qw_document_view_count/kind()` 按枚举序 flow(0) < fixed(1) < presentation(2) < sheet(3) 枚举。文档**可以**不含任何视图（空 `views`）；发布/认证的 T1 文档**必须**至少含一个视图。

`QwDocument` 的 `id`、`source`、`metadata`、视图、warnings、losses 在 `qw_document_builder_finish` 成功后**禁止**修改；`qw_document_free()` 释放整个 arena。

---

## 3. 通用约定

### 3.1 字符串与编码

- 所有字符串为 UTF-8、NUL 结尾、arena 所有；跨调用有效直到 `qw_document_free`。
- 可选字符串用 `NULL` 表示“未设置”；JSON 中对应键**必须**省略（**禁止**写 `null`）。
- `QwRun.text` 在成功构建后**禁止**为 `NULL`；其他字符串可为 `NULL`。
- 字符串内容**禁止**包含生成时刻、随机值、UUID、指针地址或进程信息。

### 3.2 可选数字的 has_* 模式

| 宿主 | 字段 | 标志 | 语义 |
|---|---|---|---|
| `QwRun`、`QwBlock`、`QwCell`、`QwTable`、`QwFixedBlock`、`QwShape`、`QwLink` | `bbox` | `has_bbox` | 为 0 时 bbox 无效且不序列化 |
| `QwRun`、`QwBlock`、`QwTable`、`QwFixedBlock` | `confidence` | `has_confidence` | 0..1；为 0 时不序列化 |
| `QwFixedTextRun` | `transform` | `has_transform` | 为 0 时不序列化 |
| `QwFixedPage` | `reading_order_confidence` | `has_reading_order_confidence` | 仅当 `reading_order_count > 0` 有意义 |
| `QwMetadata` | `page_count` | `has_page_count` | 为 0 时不序列化 |
| `QwFixedBlock`、`QwShape` | `table` | `has_table` | fixed/shape 表格载荷的存在标志 |
| `QwLink` | `fixed_page`、`slide_index` | `has_fixed_page`、`has_slide_index` | 0 是合法值，必须用标志区分 |
| `QwProvenance` | `confidence` | `has_confidence` | 为 0 时不序列化 |

不使用 has_* 的“0 即未设置”字段：`font_size`（point，0 未设置）、`color`/`highlight_color`/`stroke_color`/`fill_color`/`font_color`（0 未设置）、`layer`（0 为默认层）、`z_order`（0 为默认）、`line_width`（0 未设置）、`row_span`/`column_span`（默认且最小 1）、`list.level`（默认 1）、`list.ordinal`（0 未设置）、`heading_level`（规范值 1..6；序列化器对 0 回退为 1，provider **禁止**依赖该回退）。

### 3.3 枚举

C 枚举是 ABI 的一部分，**禁止**改变既有枚举值数值；JSON 使用稳定小写名字（`qw_*_name()`），**禁止**序列化整数。

| 枚举 | JSON 取值（按 C 值顺序） |
|---|---|
| `QwViewKind` | `flow`、`fixed`、`presentation`、`sheet` |
| `QwTier` | `T1`、`T2`、`T3`；未知值序列化为 `unknown` |
| `QwQuality` | `A`、`B`、`C`；未知值序列化为 `unknown` |
| `QwBlockKind` | `paragraph`、`heading`、`list`、`table`、`figure`、`caption`、`quote`、`code`、`footnote`、`hr`、`page_break` |
| `QwListKind` | `unordered`、`ordered` |
| `QwFixedBlockKind` | `text`、`image`、`path`、`table` |
| `QwShapeKind` | `text`、`image`、`table`、`chart`、`path` |
| `QwSheetValueKind` | `empty`、`text`、`number`、`boolean`、`error`、`date` |
| `QwCellAlignment` | `left`、`center`、`right`（`QW_ALIGN_DEFAULT` 省略） |
| `QwLinkKind` | `flow_to_fixed`、`flow_table_to_sheet`、`slide_to_fixed` |
| `QwLossFeature` | `text`、`layout`、`style`、`table`、`image`、`link`、`footnote`、`formula`、`metadata` |
| `QwLossSeverity` | `none`、`cosmetic`、`structural`、`content` |
| `QwTextStyleFlag` | `flags` 数组：`bold`、`italic`、`underline`、`strikethrough`、`superscript`、`subscript`、`small_caps`、`code` |
| `QwRepairLevel` / `QwDamageKind` | 见 `REPAIR_SPEC.md` |

### 3.4 几何

- 坐标系：**左上角原点、y 向下、单位 point（1/72 英寸）**，作用于所有视图。
- 输入格式的原生坐标系（如 PDF 左下原点）**必须**由 provider 在读取时转换；写入时再转回目标格式。旋转在读取时归一化（`QwFixedPage.rotation` 规范值为 0；仅当来源确实携带未归一化旋转时允许非 0）。
- `QwBBox` 序列化为 `[x0, y0, x1, y1]`；**应当**满足 `x0 <= x1`、`y0 <= y1`，否则 conformance 视为缺陷。
- `QwMatrix` 序列化为 6 元数组 `[a, b, c, d, e, f]`（PDF 式仿射矩阵语义）。
- `QwBBox`、`QwMatrix` 都是必填载荷，出现即序列化，不受 has_* 控制。

### 3.5 颜色

- `uint32_t` 值格式 **0xAARRGGBB**，0 表示未指定。
- JSON 形式为 `"#aarrggbb"`：`#` + 8 位小写十六进制（序列化器 `"\"#%08lx\""`）。
- 未指定颜色**禁止**序列化；provider **禁止**用 0 以外的“透明/默认”魔法值。

### 3.6 数值与置信度

- 置信度取值 0..1（含端点）；**禁止**由 provider 编造；无法估计时**必须**令 `has_confidence = 0` 而不是填 0.5。
- `row_span`/`column_span`、`row_count`/`column_count` 等计数为非负整数（C `size_t`）。
- `QwMetadata.created`/`modified` 只允许记录源文件中**实际存在**的时间字符串；**禁止**生成当前时间。

---

## 4. Flow 视图

`QwFlowView { QwSection *sections; size_t section_count; }`，JSON `views.flow`，键序 `sections`。

`QwSection`：

| C 字段 | 类型 | 可选性 | 默认/约束 | JSON |
|---|---|---|---|---|
| `id` | `const char *` | 必填 | 构建器写入 `flow:section:<n>`（n 从 0） | `id` |
| `blocks` | `QwBlock *` | 必填 | finish 前为 `NULL` | `blocks` |
| `block_count` | `size_t` | 必填 | | 由数组长度隐含 |

`QwBlock`：

| C 字段 | 类型 | 可选性 | 默认/约束 | JSON |
|---|---|---|---|---|
| `id` | `const char *` | 必填（构建器写入） | `flow:block:<n>`，跨 section 全局递增 | `id` |
| `kind` | `QwBlockKind` | 必填 | §3.3 | `type` |
| `runs` / `run_count` | `QwRun *` / `size_t` | 可空 | 空数组省略 | `runs` |
| `list` | `QwListInfo` | 仅 `list` | 无条件序列化 | `list` |
| `heading_level` | `int` | 仅 `heading` | 1..6；序列化器对 0 回退 1 | `level` |
| `table` | `QwTable` | 仅 `table` | 无条件序列化（可空表） | `table` |
| `figure` | `QwFigure` | 仅 `figure` | 无条件序列化图像的 JSON 对象 | `figure` |
| `figure.caption` | `const char *` | 可空 | 序列化为 block 同级键（**不在** `figure` 内） | `caption` |
| `language` | `const char *` | 仅 `code` 可空 | 代码语言标识 | `language` |
| `bbox` | `QwBBox` | 可选 | `has_bbox` | `bbox` |
| `confidence` | `double` | 可选 | `has_confidence` | `confidence` |

`QwListInfo`：`kind`（必填，`unordered`/`ordered`）、`level`（必填，1 起，1 为顶层）、`marker`（可空，如 `"-"`、`"1."`）、`ordinal`（可空，有序列表的 1 基序号）。

`QwRun`：

| C 字段 | 类型 | 可选性 | 默认/约束 | JSON |
|---|---|---|---|---|
| `text` | `const char *` | 必填 | 成功构建后非 NULL | `text` |
| `style` | `QwTextStyle` | 可选 | 空样式整体省略 | `style` |
| `href` | `const char *` | 可空 | 链接目标 | `href` |
| `bbox` | `QwBBox` | 可选 | `has_bbox` | `bbox` |
| `confidence` | `double` | 可选 | `has_confidence` | `confidence` |

`QwTextStyle` 键序 `font_family`、`font_name`、`language`、`font_size`、`color`、`highlight_color`、`flags`；全部可空/为 0 时省略。`flags` 为枚举名数组，顺序固定按位序。

`QwTable`：`row_count`、`column_count`、`has_header`（仅 true 时序列化 `header`）、`cells`/`cell_count`（**必须**行主序：row 优先、再 column）、`bbox`（可选）、`confidence`（可选）。JSON 键序：`rows`、`columns`、`header`、`bbox`、`confidence`、`cells`。

`QwCell`：`row`、`column`（必填）、`row_span`/`column_span`（默认 1；仅在 >1 时序列化）、`is_header`（仅 true 时序列化 `header`）、`text`（可空）、`runs`/`run_count`（可空）、`bbox`（可选）。JSON 键序：`row`、`column`、`row_span`、`column_span`、`header`、`text`、`runs`、`bbox`。

`QwFigure { QwImage image; const char *caption; }`。`QwImage` 键序：`media_type`、`name`、`href`、`pixel_width`、`pixel_height`、`alt`、`data_base64`；全部可空。约束：

- `pixel_width` 与 `pixel_height` **必须**同时出现（序列化器在任一 >0 时同时写出；另一侧可为 0）。
- `data_base64` 仅在 `data != NULL && size > 0` 时写出；内容为内嵌图像字节的标准 Base64（RFC 4648，带 padding、无换行）。
- `href` 是外部引用，`data` 是内嵌字节，二者**可以**并存；provider **禁止**解引用 `href`（无网络）。

---

## 5. Fixed 视图

`QwFixedView { QwFixedPage *pages; size_t page_count; }`，JSON `views.fixed`，键序 `pages`。

`QwFixedPage`：

| C 字段 | 类型 | 可选性 | 约束 | JSON |
|---|---|---|---|---|
| `index` | `size_t` | 必填 | 0 基页序 | `index` |
| `width` / `height` | `double` | 必填 | point | `width`、`height` |
| `rotation` | `int` | 可选 | 读取时归一化；0 省略 | `rotation` |
| `blocks` / `block_count` | `QwFixedBlock *` / `size_t` | 必填 | finish 前为 `NULL` | `blocks` |
| `reading_order` | `size_t *` | 可选 | 页内块索引数组；仅 count>0 时序列化 | `reading_order` |
| `reading_order_confidence` | `double` | 可选 | `has_reading_order_confidence` | `reading_order_confidence` |

`QwFixedBlock`：

| C 字段 | 类型 | 可选性 | 约束 | JSON |
|---|---|---|---|---|
| `id` | `const char *` | 必填（构建器写入） | `fixed:page:<p>:block:<n>`，n 页内从 0 | `id` |
| `kind` | `QwFixedBlockKind` | 必填 | §3.3 | `type` |
| `layer` | `int` | 可选 | ≥0；0 省略 | `layer` |
| `bbox` | `QwBBox` | 必填 | 无条件序列化 | `bbox` |
| `text_runs` / `text_run_count` | `QwFixedTextRun *` / `size_t` | 仅 `text` | 空省略 | `text_runs` |
| `image` | `QwImage` | 仅 `image` | 无条件序列化（可为空对象） | `image` |
| `table` | `QwTable` | 仅 `table` 且 `has_table` | | `table` |
| `path_data` | `const char *` | 仅 `path` 可空 | SVG path 命令串 | `path` |
| `stroke_color` / `fill_color` | `uint32_t` | 仅 `path` 可选 | 0 省略 | `stroke_color`、`fill_color` |
| `line_width` | `double` | 仅 `path` 可选 | >0 时序列化 | `line_width` |
| `confidence` | `double` | 可选 | `has_confidence` | `confidence` |

`QwFixedTextRun`：`text`（必填）、`bbox`（必填，无条件序列化）、`font_name`（可空）、`font_size`（>0 时序列化）、`color`（0 省略）、`transform`（可选，6 元数组）。

---

## 6. Presentation 视图

`QwPresentationView { QwSlide *slides; size_t slide_count; }`，JSON `views.presentation`，键序 `slides`。

`QwSlide`：`index`（0 基，必填）、`width`/`height`（point，必填）、`notes`（可空，演讲者备注纯文本）、`shapes`/`shape_count`（必填；finish 前 `NULL`）。JSON 键序：`index`、`width`、`height`、`notes`、`shapes`。

`QwShape`：

| C 字段 | 类型 | 可选性 | 约束 | JSON |
|---|---|---|---|---|
| `id` | `const char *` | 必填（构建器写入） | `slide:<n>:shape:<n>`，页内从 0 | `id` |
| `kind` | `QwShapeKind` | 必填 | §3.3 | `type` |
| `name` | `const char *` | 可空 | 源形状名 | `name` |
| `bbox` | `QwBBox` | 可选 | `has_bbox` | `bbox` |
| `z_order` | `int` | 可选 | ≥0；0 省略 | `z_order` |
| `runs` / `run_count` | `QwRun *` / `size_t` | 仅 `text` 可空 | | `runs` |
| `image` | `QwImage` | 仅 `image` | 无条件序列化（可为空对象） | `image` |
| `table` | `QwTable` | 仅 `table` 且 `has_table` | | `table` |
| `chart_kind` / `chart_title` | `const char *` | 仅 `chart` 可空 | 如图表类型 `"bar"` | `chart_kind`、`chart_title` |
| `path_data` | `const char *` | 仅 `path` 可空 | | `path` |
| `fill_color` / `stroke_color` | `uint32_t` | 可选（所有 kind） | 0 省略 | `fill_color`、`stroke_color` |

`chart_kind`/`chart_title` 只描述图表元信息；图表数据**不**在本版 IR 中结构化，写入端**必须**按 loss 规则声明 `formula` 或 `table`/`text` 的相应损失，**禁止**伪造数据系列。

---

## 7. Sheet 视图

`QwSheetView { QwWorksheet *worksheets; size_t worksheet_count; }`，JSON `views.sheet`，键序 `worksheets`。

`QwWorksheet`：`name`（必填；源无名时构建器应填 `"Sheet1"` 之类稳定名）、`row_count`/`column_count`（必填，至少覆盖所有单元格）、`cells`/`cell_count`（必填；**必须**行主序）、`merges`/`merge_count`（可选；`[first_row, last_row, first_column, last_column]`，端点含）。JSON 键序：`name`、`rows`、`columns`、`cells`、`merges`。

`QwSheetCell`：

| C 字段 | 类型 | 可选性 | 约束 | JSON |
|---|---|---|---|---|
| `row` / `column` | `size_t` | 必填 | 0 基 | `row`、`column` |
| `kind` | `QwSheetValueKind` | 必填 | §3.3 | `kind` |
| `text` | `const char *` | 可空 | TEXT/DATE/ERROR 的显示值；其他类型可为缓存文本 | `text` |
| `number` | `double` | 仅 `number` | 无条件序列化 | `number` |
| `boolean` | `int` | 仅 `boolean` | 无条件序列化 | `boolean` |
| `formula` | `const char *` | 可空 | 公式原文（不含 `=` 约定由 provider 统一） | `formula` |
| `style` | `QwCellStyle` | 可选 | 空样式整体省略 | `style` |
| `row_span` / `column_span` | `size_t` | 可选 | ≥1，>1 时序列化 | `row_span`、`column_span` |

`QwCellStyle` 键序：`number_format`、`bold`、`italic`、`font_color`、`fill_color`、`alignment`；`bold`/`italic` 为 true 才序列化，`alignment` 为默认值时省略。

`QwCellRange { first_row, last_row, first_column, last_column }`（全部含端点）。

---

## 8. 跨视图链接

`QwLink` 由 `qw_document_builder_add_link()` 加入；JSON 键序：`kind`、`flow_block_id`、`fixed_page`、`slide_index`、`bbox`、`sheet_name`。

| C 字段 | 类型 | 可选性 | 约束 |
|---|---|---|---|
| `kind` | `QwLinkKind` | 必填 | 决定其余字段语义 |
| `flow_block_id` | `const char *` | 可空 | 指向 `flow:block:<n>` |
| `fixed_page` | `size_t` | 可选 | `has_fixed_page` |
| `slide_index` | `size_t` | 可选 | `has_slide_index` |
| `bbox` | `QwBBox` | 可选 | `has_bbox` |
| `sheet_name` | `const char *` | 可空 | Sheet 链接目标 |
| `range` | `QwCellRange` | 可空 | 语义上有值，但 v1.0 序列化**未写出**（见 §16） |

链接**必须**引用同一文档内存在的 ID/索引；conformance 校验引用完整性。链接是 writer 选视图、loss 计算与调试的元数据，**禁止**作为内容承载。

---

## 9. ID 方案

### 9.1 Document.id

规范形式 `sha256:<64 位小写 hex>`。实现（`api.c` + `ir.c`）的计算链：

1. `source_tag = "sha256:" + hex(SHA-256(源字节))`，源为完整文件字节；不可 seek 的源先由 core 缓冲为内存源，因此哈希覆盖全部输入字节。
2. `options_tag = "sha256:" + hex(SHA-256(规范化读选项文本))`；选项文本格式由 `qw_read_options_hash` 固定（`read|pw=<0/1>|path=<...>|hint=<...>|range=<...>|repair=<...>|views=<...>|bytes=...|pages=...|blocks=...|depth=...|inflate=...|mem=...`）。密码只哈希“是否存在”，不哈希明文。
3. `Document.id = "sha256:" + hex(SHA-256(source_tag ‖ 0x00 ‖ options_tag))`（`qw_compute_id`）。
4. `qw_document_builder_set_id()` 可覆盖计算值；仅允许用于“从已序列化 IR 往返重建”的场景，**禁止** provider 伪造 ID。

稳定性：同一输入字节 + 同一读选项 → 同一 `id`；禁止依赖时间、路径以外的环境。注意 `source_path` 参与选项哈希（见 §16 偏差 3）。

### 9.2 视图内 ID

| 视图 | 规范格式 | 生成规则 |
|---|---|---|
| Flow section | `flow:section:<n>` | n 为 section 构建顺序，0 基 |
| Flow block | `flow:block:<n>` | n 为全文档 block 构建顺序（跨 section），0 基 |
| Fixed block | `fixed:page:<p>:block:<n>` | p 为页 `index`；n 为页内构建顺序，0 基 |
| Presentation shape | `slide:<n>:shape:<n>` | 第一个 n 为 slide `index`，第二个为页内 shape 顺序，0 基 |

- 同一输入 + 同一选项下 ID 稳定、可复现；并发读取不同文档互不影响。
- Sheet 单元格**没有** ID 字段（见 §16 偏差 2）；引用使用 `sheet_name` + `QwCellRange`。
- ID 是逻辑标识，不是持久化主键；**禁止**跨文档引用。

---

## 10. Provenance

`QwProvenance`：

| C 字段 | 类型 | 可选性 | 说明 |
|---|---|---|---|
| `reader_id` | `const char *` | 必填 | 与 provider 描述符 `id` 一致 |
| `reader_version` | `const char *` | 必填 | 与 provider 描述符 `version` 一致 |
| `options_hash` | `const char *` | 必填 | `sha256:<hex>`，等于 §9.1 的 `options_tag` |
| `confidence` | `double` | 可选 | 文档级置信度 0..1 |
| `ranges` / `range_count` | `QwByteRange *` / `size_t` | 可选 | provider 实际消费的源字节区间 |

- `QwByteRange` 序列化为 `[offset, size]`；**应当**按 offset 升序、互不重叠。
- `qw_read` 在调用 provider 前写入 reader id/version、options hash，`has_confidence = 0`；reader **可以**再调用 `qw_document_builder_set_provenance()` 补充 confidence（但**必须**保持 id/version/hash 不变）。
- provenance 是诊断与审计信息，**禁止**成为内容语义的一部分；缺失时序列化器整体省略 `provenance`。

---

## 11. Warning 与 Loss 模型

### 11.1 Warnings

`QwWarning { code, message, location }`；`code` 必填且稳定（`domain/reason`，见 `ERROR_TAXONOMY.md`），`message` 人可读 UTF-8，`location` 可选定位串。warnings 顺序为产生顺序；provider **必须**保证同一输入产生相同顺序。warnings **禁止**承载失败状态（失败用 `QwError`）。

### 11.2 Losses

`QwLoss { feature, severity, detail }`；`feature` 为掩码枚举，`severity` 枚举值按严重度递增（none(0) < cosmetic(1) < structural(2) < content(3)），`detail` 可空。

| feature | 语义 | 默认 severity（core 计算） |
|---|---|---|
| `text` | 文本字符丢失 | content |
| `image` | 图像丢失 | content |
| `table` | 表格结构/单元格值丢失 | content |
| `link` | 超链接丢失 | content |
| `footnote` | 脚注丢失 | content |
| `formula` | 公式丢失 | content |
| `layout` | 版式/分页/定位丢失 | structural |
| `style` | 字符/段落样式近似或丢失 | cosmetic |
| `metadata` | 元数据丢失 | cosmetic |

规则：

- `content` 指文本、图片、表格单元格值、链接、脚注、公式的丢失；`layout` 丢失为 structural；样式/元数据为 cosmetic。
- **T1 转换禁止未声明的 content loss**：只要源文档存在某 content 级 feature 而 writer 的 `preserves` 不包含它，报告中**必须**存在同 feature 的 loss 条目（core 会自动生成，writer 自报的投影损失另行追加）。
- 同一 feature 的同一 severity 在 T1 输出中**应当**只出现一次（取最高 severity）；core 对自身计算的 loss 去重，writer 追加时**应当**自行合并。
- `detail` **禁止**包含猜测性内容；描述损失事实，不描述“我们猜它原本是什么”。

---

## 12. 所有权、生存期与构建器规则

### 12.1 单一 arena

- 每个 `QwDocumentBuilder` 持有一个 `QwArena`；finish 后 arena 转移给 `QwDocument`。
- arena 分配**禁止**单独释放；`qw_document_free()` 销毁整个 arena。
- arena **不**线程安全：一个 builder 只在单线程使用；finished document 可被任意多线程只读并发访问。

### 12.2 不可变性

- `qw_document_builder_finish()` 成功后，文档图（视图、块、run、表格、图像、字符串、warnings、losses、links）**禁止**修改。
- 访问器返回的指针在下一次 `qw_document_free()` 前有效；**禁止**写入。
- `qw_document_arena()` 仅供 core 序列化/解析内部使用；provider **禁止**在 finish 后取 arena 分配。

### 12.3 指针失效规则（builder add_*）

- `add_*` 返回的指针（`QwSection*`、`QwBlock*`、`QwRun*`、`QwFixedPage*`、`QwFixedBlock*`、`QwFixedTextRun*`、`QwSlide*`、`QwShape*`、`QwWorksheet*`、`QwSheetCell*`）**只在没有对同一父容器再次 add 之前有效**；再次 add 可能使底层向量扩容，旧指针不得继续使用或跨 add 保存。
- finish 前 `section->blocks`、`page->blocks`、`slide->shapes` 为 `NULL` 且 `block_count`/`shape_count` 只增不减；**禁止**在 finish 前遍历这些数组。
- `QwSection.id`、`QwBlock.id`、`QwFixedBlock.id`、`QwShape.id` 由构建器自动写入；provider **禁止**覆盖。
- 视图通过 add_* 自动启用；`qw_document_builder_enable_view()` 用于显式启用空视图，重复启用是 no-op。

### 12.4 复制语义

**复制参数**的构建器函数（provider 可传临时指针）：`qw_document_builder_set_source()`、`set_provenance()`、`set_id()`、`set_fingerprint()`、`add_warning()`、`add_loss()`、`add_link()`（含字符串）、`block_set_figure()`（含图像字节）、`fixed_page_set_reading_order()`（含数组）。

**不复制**的字段：直接赋值到结构体的所有指针（如 `run->text`、`run->style.font_family`、`block->language`、`metadata->title`、`worksheet->name`、fixed block/shape 的 `image`、`sheet cell->formula` 等）**必须**指向 `qw_document_builder_arena()` 分配的内存（`qw_arena_strdup/strndup/printf` 或 `qw_arena_alloc`）。违反会导致悬挂指针。

### 12.5 构建流程

```c
QwError error; qw_error_clear(&error);
QwDocumentBuilder *b = qw_document_builder_create(&error);
QwArena *a = qw_document_builder_arena(b);
/* 先 set_fingerprint/set_source/set_provenance；再建视图；最后 finish */
QwDocument *doc = qw_document_builder_finish(b, &error);
/* finish 成功后 builder 已被释放，禁止再用；失败时 builder 仍归 provider 所有，需 destroy */
```

`finish` 失败时：`*out_document = NULL`，`QwError` 必须被设置；provider **必须**调用 `qw_document_builder_destroy()` 释放部分构建结果。`finish` 成功后**禁止**再调用 builder 任何函数。

`qw_document_builder_set_source()` 的 `format` **必须**为规范小写格式 id；`path` 可空且**禁止**用于格式识别。`page_count` 未显式设置时，finish 会从 fixed/presentation 视图自动填充。

---

## 13. 规范 JSON 形式

规范 JSON **只能**由 `qw_document_serialize(document, "json", out)` 产出；`format` 为 `NULL` 或 `"json"`，其他值返回 `QW_STATUS_ERR_INVALID_ARGUMENT`。输出**追加**到调用者的 `QwBuffer`。

### 13.1 格式规则

| 规则 | 值 |
|---|---|
| 缩进 | 每层 2 个空格 |
| 成员分隔 | 换行 + 缩进；`"key": value`（冒号后一个空格） |
| 顶层结尾 | 以 `\n}\n` 结束 |
| 键序 | 固定，见 §13.2；**禁止**按字母序重排 |
| 数组 | 按文档序（section/block/page/slide/shape/worksheet/cell/link/warning/loss 产生顺序） |
| 浮点 | `%.6f` 后去尾零与小数点；无指数形式；整数值写整数；`-0` 规范化为 `0` |
| 非有限/超范围浮点 | NaN、Inf、`|v| > 1e17` 序列化为 `0`（这是序列化器的规范化行为；provider **禁止**用它掩盖错误坐标，构建时应拒绝荒谬值） |
| 字符串转义 | `"`→`\"`、`\`→`\\`、`\b \f \n \r \t` 用短转义；其余 <0x20 字节写 `\u00xx`；≥0x20 的字节原样输出（UTF-8 直通） |
| 整数 | 十进制无符号 |
| 空数组 | `[]` |
| 空对象 | 序列化器输出 `{\n<indent>}` 形式；解析器**必须**同时接受 `{}` |

### 13.2 键序

| 对象 | 规范键序 |
|---|---|
| 顶层 | `schema_version`、`id`、`source`、`metadata`?、`views`、`links`、`provenance`?、`warnings`、`losses` |
| source | `format`、`size`、`path`?、`sha256`? |
| metadata | `title`?、`author`?、`subject`?、`keywords`?、`language`?、`creator`?、`producer`?、`created`?、`modified`?、`page_count`? |
| views | `flow`?、`fixed`?、`presentation`?、`sheet`? |
| flow | `sections`；section：`id`、`blocks` |
| block | `id`?、`type`、`level`?、`list`?、`language`?、`runs`?、`table`?、`figure`?、`caption`?、`bbox`?、`confidence`? |
| run | `text`、`style`?、`href`?、`bbox`?、`confidence`? |
| style | `font_family`?、`font_name`?、`language`?、`font_size`?、`color`?、`highlight_color`?、`flags`? |
| table | `rows`、`columns`、`header`?、`bbox`?、`confidence`?、`cells` |
| cell(flow) | `row`、`column`、`row_span`?、`column_span`?、`header`?、`text`?、`runs`?、`bbox`? |
| image | `media_type`?、`name`?、`href`?、`pixel_width`?、`pixel_height`?、`alt`?、`data_base64`? |
| fixed | `pages`；page：`index`、`width`、`height`、`rotation`?、`blocks`、`reading_order`?、`reading_order_confidence`? |
| fixed block | `id`?、`type`、`bbox`、`layer`?、`text_runs`?、`image`?、`table`?、`path`?、`stroke_color`?、`fill_color`?、`line_width`?、`confidence`? |
| fixed text run | `text`、`bbox`、`font_name`?、`font_size`?、`color`?、`transform`? |
| presentation | `slides`；slide：`index`、`width`、`height`、`notes`?、`shapes` |
| shape | `id`?、`type`、`name`?、`bbox`?、`z_order`?、`runs`?、`image`?、`table`?、`chart_kind`?、`chart_title`?、`path`?、`fill_color`?、`stroke_color`? |
| sheet | `worksheets`；worksheet：`name`、`rows`、`columns`、`cells`、`merges`? |
| sheet cell | `row`、`column`、`kind`、`text`?、`number`?、`boolean`?、`formula`?、`row_span`?、`column_span`?、`style`? |
| cell style | `number_format`?、`bold`?、`italic`?、`font_color`?、`fill_color`?、`alignment`? |
| link | `kind`、`flow_block_id`?、`fixed_page`?、`slide_index`?、`bbox`?、`sheet_name`? |
| provenance | `reader_id`、`reader_version`、`options_hash`、`confidence`?、`ranges`? |
| warning | `code`、`message`?、`location`? |
| loss | `feature`、`severity`、`detail`? |

`?` 表示条件出现；其余键在该对象出现时**必须**存在。

### 13.3 确定性

- **禁止**写入生成时刻、随机数、UUID、进程/机器相关值。
- 同一文档重复序列化**必须**字节一致；`parse(serialize(d))` 再序列化**必须**与原字节完全一致（往返不变式）。
- 集成方**禁止**自行格式化或重排 IR JSON 后再声称是规范形式；规范形式的唯一判定标准是与序列化器字节一致。

---

## 14. 解析容忍与未知字段

`qw_document_parse()`（G1 实现）的契约要求：

- `schema_version` 缺失或不是 `"1.0"` → 失败（`json/schema_version`，`UNSUPPORTED`）。
- 必填字段缺失/类型错误 → 失败（`json/missing_field`、`json/type_mismatch`，`FORMAT`）。
- **未知字段必须忽略**，且**不得**改变已知字段语义；未知枚举值**不得**静默丢弃内容（见 §15）。
- 重复键**应当**拒绝（规范形式不产生重复键）。
- 解析产生的文档是新的 arena 文档；`id`、`schema_version` 等信封字段保持原值（显式 `set_id`）。
- 解析器与序列化器共享同一份 schema 校验；conformance 必须用 `IR_V1_SPEC` 对应的 JSON Schema 交叉验证。

当前实现状态：`qw_document_parse()` 已实现，`tests/json_test.c` 断言 `serialize(parse(serialize(doc)))` 与原文逐字节一致，并对畸形/越深/非法转义输入返回 `FORMAT` 错误。

---

## 15. 演化策略

1. **只加不破**：1.x 只允许追加可选字段、追加可被旧解析器安全忽略的枚举值；既有字段名、类型、含义、键序**禁止**改变。
2. **语义变更升 major**：任何改变既有字段/枚举语义、删除/重命名字段、改变规范键序或 ID 计算语义的变更**必须**升 `schema_version` 到 2.0，并提供迁移说明。
3. **枚举追加规则**：新增 block/shape/cell/loss 等枚举值必须同时声明旧版本的降级行为；无法安全降级的枚举追加**必须**升 major。C 枚举值追加到末尾，**禁止**插入。
4. **conformance 按 schema 键控**：语料与 conformance suite 以 `schema_version`（外加 suite 版本）为键；1.0 的基线不得被 1.x 覆盖。
5. 可选二进制形态（后置）：如引入，必须与 JSON 共享同一 schema 语义，且不破坏 v1 JSON 契约。

---

## 16. 实现偏差与已知缺口

以下条目是“计划/任务表述”与已实现头文件/代码的差异，按头文件与实现记录，G1 前不得再扩大：

1. **`QwLink.range` 已序列化**：`kind = flow_table_to_sheet` 或 range 任一字段非零时，序列化为 `"range": [first_row, last_row, first_column, last_column]`；解析器按同一形态回读，未知成员忽略。
2. **Sheet 单元格无 ID**：`V0.4_PLAN.md` §5.4 提到 `sheet:<name>:<r>:<c>`，但 `QwSheetCell` 没有 id 字段；当前实现用 `sheet_name` + `QwCellRange` 表达。规范以头文件为准。
3. **Document.id 哈希输入是标签串**：实现哈希的是 `sha256:<源字节>` ‖ `0x00` ‖ `sha256:<规范化选项>` 两个标签。选项串包含 password 在场位、format_hint、页范围、repair、view_hints 与六个 limits；**不含**源路径，因此同字节不同路径得到相同 id。语义仍是稳定内容指纹；变更该算法需同步修订本文与 conformance 固定值。
4. **provenance confidence 初值**：`qw_read` 以 `has_confidence = 0` 写入 provenance；文档级置信度需 reader 自行补充，纯 Flow/TXT 类 reader 通常不提供。
5. **`qw_document_parse` 已实现**：见 §14。
6. **`qw_document_native_view` 的偏好序**：fixed > presentation > sheet > flow（`ir.c`），而不是计划 §6.3 的“最高保真视图”泛述；`CONVERSION_MATRIX.md` 以此为准。
7. **Feature 检测粒度**：`qw_document_features()` 不扫描 Fixed 视图的文字 run 样式/链接（只按块类型检测 text/image/table）；Sheet 视图只检测 layout/text/formula，不检测 table。因此 core 自动 loss 是**下限**，writer **必须**自报其投影造成的额外损失（见 `CONVERSION_MATRIX.md` §6）。

---

## 17. 访问 API（草案索引）

| 目标 | API |
|---|---|
| 视图 | `qw_document_flow()`、`qw_document_fixed()`、`qw_document_presentation()`、`qw_document_sheet()`；缺失视图返回 `NULL` |
| 信封 | `qw_document_id()`、`qw_document_schema_version()`、`qw_document_source()`、`qw_document_metadata()`、`qw_document_provenance()`、`qw_document_links()`、`qw_document_warnings()`、`qw_document_losses()` |
| 视图元信息 | `qw_document_view_mask()`、`qw_document_view_count()`、`qw_document_view_kind()`、`qw_document_native_view()` |
| 迭代 | `qw_flow_blocks()`/`qw_flow_block_next()`、`qw_fixed_pages()`/`qw_fixed_page_next()`、`qw_presentation_slides()`/`qw_slide_next()`、`qw_sheet_sheets()`/`qw_sheet_next()` |
| 度量 | `qw_document_metrics()`、`qw_document_bytes()` |
| 构建 | `ir.h` 的 `qw_document_builder_*` / `qw_*_add_*` 系列 |
| 序列化 | `qw_document_serialize()`、`qw_document_parse()`；JSON 是 v1 唯一规范形态 |

完整签名以 `libraries/quirewise-core/include/quirewise/core/*.h` 为准（API 草案即头文件）。
