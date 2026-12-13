# 从静态网格到可复用的环境交互

## 五分钟接入

将 [发布包](https://github.com/uq-games/GroveInteraction/releases/tag/v1.4.0) 中的 GroveInteraction.zip 解压到 UE 5.9 C++ 工程的 Plugins 文件夹。保留整个 Content、Source 与 uplugin。用编辑器构建目标编译，启用 Niagara。内容浏览器设置中打开「显示插件内容」即可查看示例资产。

1. 在一个空 Actor 蓝图添加 Static Mesh 并指定模型，然后添加 Interaction 组件。或把网格直接拖入场景，在关卡实例上添加相同组件。
2. 选中 Interaction，选择冰封碎裂预设。在 Freeze 行单独看表现。暂停并拖动到生长阶段。编辑 Thickness 只影响当前层，恢复后再次读取上游值。
3. 切换到 BlackIce 比较。要制作新风格，点「表现另存为」，将副本保存至项目自己的目录，再调整 Pattern、Tint、Growth、Density 和轨道。菜单在展开时查询 Asset Registry，按路径列出可选风格。
4. 检查材质槽提示。遮罩叶片、半透明和已叠加外部效果的槽保持原状。全局 Overlay 已占用时保留完整原效果。晶簇依赖静态网格的表面查询，遇到无碰撞网格会降级。停止预览不会写入原网格。
5. 游戏里用蓝图引用 Interaction，在碰撞、法术命中或输入回调中调用 Interact。已有真实撞击点时用 Interact At 并传入世界坐标和法线。加组件本身不会自动绑定任意游戏的攻击事件。

## 一次冰冻的流程

```mermaid
flowchart LR
    Input[Ice 命中] --> Bus[WorldSubsystem]
    Bus --> Match[组件匹配规则]
    Match --> Behavior[Freeze 实例]
    Behavior --> Tags[状态与移动限制]
    Behavior --> Player[表现播放器]
    Profile[表现 DataAsset] --> Player
    Player --> Surface[局部命中位置与表面 MID]
    Player --> Effects[晶簇、粒子与声音]
    Tags --> Match
```

| 操作 | 观察 |
|---|---|
| 给新岩石输入 Grove.Input.Impact 30 | 缺少 Frozen，保持原状。 |
| 输入 Grove.Input.Ice | 规则匹配后启动 Freeze。 |
| 输入 Grove.Input.Impact 29 | 保持冻结。 |
| 紧接着输入 Grove.Input.Impact 30 | 同一条规则依次执行 Break 和 Regenerate。真实对象隐藏、代理重建、原物恢复。 |
| 再次输入 Ice，然后 Water | 提前解除冻结。换成普通灭火预设时默认只清理 Burning。 |

示例 C++ 调用可在 [CanopyMode.cpp](https://github.com/uq-games/Grovewatch/blob/v1.4.0/Examples/Canopy/Source/Canopy/CanopyMode.cpp) 查看。调用模块声明 GroveInteraction 依赖，包含 Interaction/Interaction.h。通过组件的 Interact 或 InteractAt 投递事件。角色位移、传播与伤害由玩法执行，声音或粒子加载失败不会补发命中。

## 做一棵能引燃草丛的树

选择 FireTree。确认转轴和落点，只有允许转动的根和网格才能正常倒塌。对树输入 Grove.Input.FireImpact，强度 30，方向沿水平 +X。把可击退目标放在树干经过的线段附近，把 DryGrass 放在落点旁，再把 PowderBarrel 放在草丛传播范围内。受击目标需要有效的 CharacterMovement 或模拟物理的根组件。

树干传播使用地面平面上的线段距离，区域使用落点与半径。树落地前输入 Water，仍能撞击，落地后不会起火。落地后灭火需要在 Clear 中显式加入 Zone 才会结束已经生成的区域。

## 如何扩展

- 新外观沿用已有行为，复制表现 DA 并替换各轨道资产。TrackId 必须唯一。保留 M_GI_Surface 的参数契约，多个表面通道共享同一 MID。
- 新玩法在蓝图继承 InteractionBehavior 并实现 Execute，明确返回是否执行成功。为行为分配唯一 BehaviorId，然后配置规则并显式绑定表现。
- 新输入通过 GameplayTag 定义。一个输入的规则在执行动作前统一匹配，后面的规则看不到本次刚授予的标签。需要立即先后执行时把动作按顺序放在同一规则。
- 老资产沿用 Legacy。直接修改共享 DA 会影响全部使用者。升级前先复制需要改变的预设。保存、重开并验证关键路径，尤其是原来刻意留空的 FX 字段。
- 独立插件、完整游戏和测试脚本的版本应匹配。发布记录与性能数据见 [验证说明](Validation.md)。
