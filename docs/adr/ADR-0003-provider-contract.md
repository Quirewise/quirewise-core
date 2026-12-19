# ADR-0003：Provider 契约（静态描述符 + 两个函数）

- 状态：Accepted（G0 冻结）
- 决策范围：`quirewise-core` 的 provider/registry 契约
- 关联：`PROVIDER_CONTRACT.md`、`provider.h`、`registry.h`

## 背景

v0.3 的格式分派硬编码在 `quirewise-pipeline`，provider 之间通过私有头互相感知；没有统一描述符，支持矩阵靠手写，注册顺序与检测逻辑不可审计。v0.4 要求能力矩阵自动生成、检测优先级确定、零运行时依赖。

## 决策

1. **一个静态描述符 + 两个函数**：`const QwProvider`（id/version/formats/extensions/read/write/limits/conformance/magic）+ `run` 读函数 + `run` 写函数。只读 provider 的 `write.run = NULL`，只写 provider 的 `read.run = NULL`。
2. **描述符是能力矩阵的唯一来源**：tier/quality/views/repair_levels/accepts/native_views/preserves/conformance 全部来自描述符；`qw_registry_describe_json()` 生成能力描述 JSON；手写支持表**禁止**。
3. **静态注册，禁止动态加载**：组合根（CLI/库消费者）调用 `qw_registry_register()`；provider 包导出 `quirewise_<family>_provider()` 与 `quirewise_<family>_register()`；v0.4 **不做** dlopen/运行时插件，插件 ABI 1.0 再议。
4. **registry 只做分派**：按 id/format/target/extension/magic 查找；首注册者胜出；不包含格式逻辑。
5. **检测优先级**：magic（最高 confidence）> 显式 `format_hint` > 扩展名提示；扩展名永不覆盖 magic。
6. **I/O 边界**：读只经 `QwSource`，写只经 `QwSink`；provider 不接触路径/文件/网络；取消在 I/O 与页/记录边界检查；limits 由 provider 执行。
7. **零全局可变状态**：provider 可重入，同一 Document 可并发读/写不同 sink。

## 后果

- 新增格式 = 新增包 + 一个描述符；发布矩阵、CLI provider 列表、检测表全部自动更新。
- 动态插件被排除在 v0.4 之外，扩展需要重新编译组合根；这是零依赖约束的代价，1.0 再评估。
- provider 描述符与实现不一致会在 conformance 暴露；虚报 `preserves` 是发布阻塞缺陷。
- 首注册者胜出的重复格式/目标需要 conformance 检查冲突，否则构建顺序会静默决定行为。

## 替代方案（未采用）

- vtable 注册 + 动态库：引入 ABI/加载器复杂度与运行时依赖风险。
- 手写能力表：v0.3 已证明会与代码脱节。
- 每个格式自带检测逻辑：检测不可审计且优先级不确定。
