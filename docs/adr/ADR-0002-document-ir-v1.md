# ADR-0002：Document IR v1

- 状态：Accepted（G0 冻结）
- 决策范围：`quirewise-core` 公共 IR 契约
- 关联：`IR_V1_SPEC.md`、`schema/ir-v1.schema.json`

## 背景

v0.3 各格式库各自定义“文档”结构，转换靠格式对硬编码；没有统一的视图、ID、provenance 与损失模型，无法自动生成质量证据，也无法做视图兼容转换。

## 决策

1. **四个视图**：Flow（章节/块/run）、Fixed（页/坐标/层）、Presentation（幻灯片/形状）、Sheet（工作表/单元格）。一个文档**可以**同时携带多个视图；读产出视图，写消费视图，转换是视图兼容投影。
2. **规范 JSON 形式**：v1 唯一规范形态是 JSON（`schema_version = "1.0"`），由 `qw_document_serialize` 产出；固定键序、两空格缩进、浮点 ≤6 位小数去尾零、无时间戳/UUID/随机、数组按文档序、`data_base64` 承载内嵌图像字节。键序与格式以序列化器字节为准，不另行手写。
3. **单 arena 所有权**：每个 Document 一个 arena；builder 的 `add_*` 返回指针在“同一父容器下一次 add”前有效；`finish` 后文档不可变，可并发只读；`qw_document_free` 释放整个图。
4. **ID 方案**：`Document.id` 为 `sha256:` 内容指纹（源哈希标签 ‖ 0x00 ‖ 选项哈希标签）；视图内 ID 规范为 `flow:block:<n>`、`fixed:page:<p>:block:<n>`、`slide:<n>:shape:<n>`；同输入同选项稳定。
5. **provenance / warning / loss 内建**：来源字节区间、reader id/version、选项哈希、置信度；warnings 与 losses 是信封成员，序列化进 IR 并与报告一致。
6. **演化策略**：只加不破；语义变更升 major；conformance suite 按 schema 版本键控；未知字段解析时忽略。
7. **不提供**公开 `validate`/`repair`/`extract` 动词；修复是读模式（ADR-0006）。

## 后果

- 所有 provider 必须按同一 IR 构建与消费，格式逻辑收敛到“如何投影视图”。
- 序列化器是规范形式的唯一实现，任何手写/重排 JSON 都不算规范形式；解析器必须容忍未知字段。
- 单 arena 简化释放与并发，但要求 provider 严格使用 arena（禁止悬挂指针）；文档不可变意味着写入端不能“就地修补”。
- ID 计算是契约的一部分：改动会破坏缓存/回归基线，必须通过规范修订与 conformance 固定值更新。

## 替代方案（未采用）

- 以格式互转矩阵为中心：组合爆炸，违背“视图兼容”原则。
- 提供可变文档 API：破坏不可变性与并发读承诺。
- 早期引入二进制序列化：增加契约面；JSON 足够支撑 diff 与绑定，二进制后置。
