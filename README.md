# GroveInteraction

**UE 5.9 · C++ · Runtime + Editor · v1.4.0**

给蓝图或场景里的普通物件添加一个 **Interaction** 组件，配置冰冻、燃烧、倒塌和连锁反应。在 Details 里换表现、拖动时间轴、检查落点，进入游戏后由同一套规则驱动。

[下载源码插件](https://github.com/uq-games/GroveInteraction/releases/download/v1.4.0/GroveInteraction.zip) · [观看 60 秒演示](https://github.com/uq-games/GroveInteraction/releases/download/v1.4.0/Demo60.mp4) · [Win64 演示](https://github.com/uq-games/GroveInteraction/releases/download/v1.4.0/Canopy-Win64.zip) · [完整游戏 Grovewatch](https://github.com/uq-games/Grovewatch) · [验证记录](https://github.com/uq-games/GroveInteraction/blob/v1.4.0/Docs/Validation.md)

![冰封岩石与编辑器工作流](https://raw.githubusercontent.com/uq-games/GroveInteraction/v1.4.0/Docs/Media/Freeze.jpg)

### 快速使用

1. 下载 Release 中的 GroveInteraction.zip，解压到 UE 5.9 C++ 工程的 Plugins 目录。确认路径为 `Plugins/GroveInteraction/GroveInteraction.uplugin`。源码仓库本身也是插件根目录，使用 Git 克隆时先安装 Git LFS 并拉取所有二进制内容。
2. 启用 Niagara 和 GroveInteraction，构建 Development Editor。打开任意 Actor 蓝图，添加 Static Mesh 和 Interaction，选「冰封碎裂」。在关卡中也可以直接给 StaticMeshActor 添加组件。
3. 点「单看表现」，拖动进度，切换白霜与黑冰。点停止后从蓝图调用 Interact，先输入 `Grove.Input.Ice`，再输入 `Grove.Input.Impact`。强度 29 保持冰封，30 破坏，随后重聚。
4. 若只想看效果，解压 Canopy-Win64.zip 后运行 Watch.cmd。程序按顺序展示 12 个样例并退出。交互式展厅见 [Grovewatch 下载页](https://github.com/uq-games/Grovewatch/releases/tag/v1.4.0)。

### 从一个组件到十种反应

| 入口 | 能做什么 |
|---|---|
| [InteractionComponent](Source/GroveInteraction/Private/InteractionComponent.cpp) | 每个物件独立持有状态和运行实例。先生成匹配快照，再执行行为。 |
| [行为](Source/GroveInteraction/Private/InteractionBehavior.cpp) | 燃烧、冻结、爆炸、破坏、倒塌、冲击、持续区域、击退、灭火和再生。 |
| [总线](Source/GroveInteraction/Private/InteractionSubsystem.cpp) | 按世界隔离传播，限制每帧事件数，在同一路径去重。 |
| [表现定义](Source/GroveInteraction/Public/Interaction/Presentation.h) | 每个风格 DataAsset 组合表面、Niagara、晶簇、碎片、地面、声音、灯光、重建代理。 |
| [播放器](Source/GroveInteraction/Private/PresentationPlayer.cpp) | 从行为生命周期取得几何和状态，处理续期、取消、换模以及视听资源回收。 |
| [编辑器](Source/GroveInteractionEditor/Private/PresentationRows.inl) | 自动发现项目中另存的表现资产。预览在临时副本上执行。 |

### 1.4 的模型适配

表面层逐槽检查。树干的不透明槽可以覆冰，遮罩树叶、透明材质和已有逐槽 Overlay 保留原貌。整个物体已有 Overlay 时让出表面层。一个世界中同一组件网格仅允许一个运行时播放器持有表面，释放后其余活动播放器可接管。表面副本无碰撞、无导航、无投影。自定义表面材质需兼容 M_GI_Surface 的参数约定。

移动中的物件按局部命中点扩散。再生时暂时移除网格，时钟继续走，目标恢复后按剩余进度重建。晶簇依赖表面查询，缺碰撞时可能只有霜层。带遮罩的槽不会长出完整的冰壳。物理击退需要有效 CharacterMovement 或模拟物理的根组件。首版定位单机、普通静态网格。更多用法见 [接入说明](https://github.com/uq-games/GroveInteraction/blob/v1.4.0/Docs/Guide.md)。

![蓝图 Details](https://raw.githubusercontent.com/uq-games/GroveInteraction/v1.4.0/Docs/Media/Blueprint.jpg)

## 内容与兼容

Presets 放八套玩法规则。Presentation/Profiles 放独立表现定义，使用轨道配置材质、碎片、粒子、范围、声音及灯光。旧内容保留 Legacy 模式。升级前先复制资产，检查差异并在副本上预览。外部 Overlay 占用时保留原效果。透明材质不会强行覆冰。GIS.VisualQuality 支持 0、1、2 三档。用 gis.LightLimit 限制灯光数量。

以下保留历史工作流说明。

## 从 1.2.0 更新

替换完整插件目录并重新编译。已有资产无需重存。先添加本地 Burn、Collapse 再选树木预设时，同 ID 同类型的本地新增项优先，预设原件保持不变。点「恢复上游行为」可单项恢复。若 ID 相同但类型不同，请先改名。自定义规则仍整组生效，想采用上游规则时可先另存当前配置，再点「恢复整组规则」。两次恢复操作都支持撤销。

燃烧中暂时清空已绑定的网格会隐藏火焰，等待正确网格恢复。等待期间燃烧计时和周期效果继续。恢复只重建 Niagara 表现，灭火、到期、销毁后不会重新点火。

UE 5.9 · Win64 · 单机环境交互。给 Actor 添加一个 **Interaction** 组件，选中它就能配置和预览。

- **蓝图默认值**　在 Actor 蓝图的组件树点「添加」，搜索 Interaction。选中它，切到「视口」。面板顶部标明当前蓝图。可编辑的继承组件同样从子蓝图的组件树进入。
- **关卡实例**　选中一个 StaticMeshActor，添加并选中 Interaction。已有组件时直接选它。顶部应显示当前实例名。改动随关卡或外部 Actor 保存。
- **安装**　把含 Source 和 Content 的完整插件目录放到 UE 5.9 C++ 项目，形成 `Plugins/GroveInteraction/GroveInteraction.uplugin`，启用 GroveInteraction 和 Niagara，重新生成项目文件并编译 Development Editor。安装时排除旧 Binaries 和 Intermediate。独立示例 Canopy 的 README 提供启动步骤。

## 一棵新导入的树

1. 直接拖入关卡，或把网格放在 Actor 蓝图的 Scene 根下。保留导入时的尺寸、轴心和 Static。添加并选中 Interaction，点「树木预设」载入 `/GroveInteraction/Tree/DA_AutoTree`。也可在内容浏览器的设置里开启显示插件内容。
2. 阅读「自动 → 组件名」后的高度与树脚偏移。多个网格时点「手选网格」按组件路径和尺寸选择。辅助网格可标记组件标签 `InteractionIgnore`。重命名或删除手选目标后要重新指定。此选择只属于蓝图或实例，另存为不会写入预设。
3. 红字列出需要可动的组件。确认后点「设为可动」，本次修改可一次撤销。继承只读时到父蓝图修改。先解决外部挂接、模拟物理、绝对位置、负缩放及倾斜问题。倒塌会移动整个 Actor。
4. 点「适配并预览」。这会显式启用自动距离，保留原手写值。暂停、拖进度、停止并恢复。预览在副本上进行。火焰锚点用局部 Z 比例，Crown 为 84%，Height 可调到 100%。Offset 为网格局部厘米。Socket 找不到时火焰回退到树冠，枢轴回退到底部。Scale By Height 按高度除以 500 缩放，再乘 Flame Scale 并受 Max Scale 限制。
5. 想只用本地行为时，添加 Burn，按需添加 Collapse，再点「补齐规则」。仅补缺少的输入，不重排原规则。已有前置条件、StopAfterMatch 和本地整组规则仍生效，切换预设后要检查覆盖。只使用 Burn 可以保留 Static。无特效时仍执行逻辑。
6. 编译并保存。PIE 可直接投递 FireImpact。真实命中由命中方获取目标组件调用 `Interact(GroveTags::FireImpact, 30, Direction)`。默认 Fire 单独点燃，FireImpact 从 30 起触发燃烧和倒塌，落地先冲击，仍在燃烧才产生火区。Water 只熄火，要清除已生成火区请把 Zone 加入 Clear。

## 从 1.1 升级

保留旧 ID、手写 Length、规则顺序和字段覆盖。原配置 Auto Length 默认关闭。旧模型的火点从根 Bounds 顶端改为所选网格高度的 84%，需要贴顶时设 Height 为 100。新倒塌默认绕网格底部，Actor、Socket、Custom 可切换。手动模式从 Actor 原点起算旧版玩法线段，不拉伸模型。自动模式从网格底部起算。旧版显式关闭 Require Base Pivot 的手动配置保留 Actor 原点。自动模式使用初始底部与旋转后的真实树梢，冲击和火区仍按 XY 计算。只支持独立、直立、正缩放的普通静态网格。植被实例、骨骼、碎片和分段折断需另行适配。

## 从空配置开始

1. 在「添加行为」的类选择器搜索 Break，保留 ID。点「添加规则」，Trigger 选择 Grove.Input.Impact，Minimum Strength 设 30，在「添加动作」选择 Break。蓝图需要编译并保存。行为由组件管理，同类行为可用不同 ID。
2. 需要倒塌预览时添加 Collapse。保持网格局部 +Z 朝上。面板会指出需要改成可动的组件。点「预览倒塌」，暂停或拖进度，再点「停止并恢复」。改变长度、半径或测试方向会刷新几何。绿色箭头指向落点，青色表示冲击，橙色表示持续区域，黄色表示燃烧传播，红色表示爆炸。燃烧特效由 Burn FX 提供。
3. 运行 PIE，按 F8 选中运行实例，分别投递 29 和 30 的 Impact。检查可见性和碰撞。游戏内改动仅在本次运行生效。
4. 用「另存为…」创建独立预设。行为复制到新资产，曲线和特效继续指向原资源。另存不改变组件的当前绑定。用「定位预设」找到共享资产，直接改它会影响引用方。Window 中的 Preset Manager 可用于批量检查。

## 从 1.0.x 升级

先备份项目和内容。旧本地数组、按 ID 的整项覆写和旧规则仍参与解析，旧单动作会迁入 Actions。无需批量重存。带「旧整项覆写」的行为继续按旧数据解析。需要恢复按字段继承时，先另存保底，恢复整项再输入要保留的差异。新版取消独立调试窗口。

- 新写入的参数按行为 ID、类型和反射字段名记录。层次依次为预设或原配置、父子蓝图、关卡实例、运行副本。只改半径时，间隔仍跟随上游。恢复箭头清除一个字段，「恢复」清除一项。规则第一次编辑复制整组，「恢复整组规则」清除这一层的规则。属性按键，初始标签按增删合并。
- 切换或清空预设保留本层修改。来源丢失或类型不匹配时提示并暂停应用参数，重新绑定后可继续使用。改名前核查跨资产引用。删除行为保留规则 ID 并提示修复，移除继承项可恢复。改完上游后，已打开的下游面板可点「刷新来源」。

## 配置契约

- 同一对象的每个行为 ID 唯一。按事件精确匹配、强度下限、Required / Any / Forbidden、ContextRequired / ContextAny / ContextForbidden 和 Conditions 判断。属性缺失不通过。Priority 大者在先，同优先级保持数组顺序。StopAfterMatch 截断后面的规则。动作启动不等待上一项结束。
- 运行开始、重载或场景复位时解析模板。实例拥有独立副本和 Values、Tags，State 仅供旧单状态 UI 兼容。Grants 随持续行为生效，所有授予方都释放后才消失，BlockedBy 阻止启动，Cancels 在启动时取消其他授予方。Ignore 保留时钟，Refresh 重置年龄，Stack 共享到期时间并受 MaxStacks 限制。瞬时动作不叠层。
- 树木例子用 Burn(Duration 8)、Collapse(Lifetime 1.2、Length 500)、Impact(ID TrunkImpact、Radius 80)、AreaEffect(ID CrownFire、Output Grove.Input.Heat、Radius 200、Period 0.5、Lifetime 5)、Extinguish。FireImpact ≥30 启动 Burn 和 Collapse，Landed 启动 TrunkImpact，第二条 Landed 要求 Burning 才启动 CrownFire，Water 启动 Extinguish。Impact 和 AreaEffect 使用事件提供的起点、落点。旧示例保留固定距离。
- Burn 可将 Attribute 设为 Grove.Attribute.Durability，配置 Loss 和 Period。Freeze 默认通过 BlockedBy 排除 Broken，取消燃烧，限制 Character 步行速度。用 Clear=Frozen 的 Extinguish 解冻。Break 和 Regenerate 在同一动作列表可先破坏再恢复。Push 支持 Character 或模拟物理的根组件。Explode 每个重置周期最多执行一次。一次性的效果资源由项目提供，插件自带树冠和火区 Niagara 及材质。

## 重击、重载和复位

- 倒塌锁定首次方向、起点和树梢。Ignore 延用原到期时间。Refresh 和 Stack 从当前姿态续播一个完整时长，以最近接受的输入为父事件，到期只发一次 Landed。Stack 增加层数，不叠加树干命中次数。自定义旋转曲线的首尾应取 0 和 1，倒塌期间由组件控制姿态，树根应保持固定。
- AreaEffect 续期改用新事件的 Hit，移动 Niagara 发射器，下一次脉冲从新周期起算。世界空间的旧粒子仍由资源决定何时消失。C++ 自定义行为可覆盖 Renew，默认更新 Cause，首次启动才调用 Execute。
- 移动对象用“原地重载”或蓝图 Reload Interaction。它取消旧任务、清空状态、重新解析配置并撤销交互引起的倾倒、隐藏和禁碰撞，保留当前位置。Regenerate 也走这条路径。“恢复开局位置”或 Reset Interaction 还将可动对象恢复到 BeginPlay 变换与初始可见性、碰撞。
- 重新注册会取消旧行为、分配新句柄。运行时按当前模板重新初始化，PIE 自动重注册沿用上次已应用的配置，避免把编辑中的半成品写入运行实例。持有句柄的适配层需重新读取 GetHandle。切换预设后请核对 Details 的同键覆写、本地新增和整组规则提示。
- 升级后若项目确实允许碎片被冻结，在 Freeze 的 BlockedBy 中显式移除 Broken。旧实例若保存过自定义值，请核查该字段。希望再生时传回出生点的项目可在自定义再生动作中调用 ResetInteraction。

## C++ 与蓝图

模块添加 GroveInteraction、GameplayTags 依赖，包含 `Interaction/Interaction.h`。在有根组件且已开始运行的 Actor 上可使用下面的代码。

```cpp
auto* C = NewObject<UInteractionComponent>(Owner);
auto* Break = NewObject<UBreakBehavior>(C);
C->Behaviors.Add(Break);
auto& R = C->Rules.AddDefaulted_GetRef();
R.Trigger = GroveTags::Impact;
R.MinimumStrength = 30;
R.Actions.Add(Break->BehaviorId);
C->RegisterComponent();
C->Interact(GroveTags::Impact, 30, FVector::ForwardVector);
```

组件的 Interact 是外部入口，SendEvent 接受带起点、命中位置、方向和上下文的事件。EmitToSelf 和 Propagate 供行为回调沿原链发送。ResetInteraction 取消旧任务并重新应用模板。通过 Adjust、SetStateTag、CancelEffects、Remaining 操作或查询实例。OnResponse 只报告接受的动作。C++ 批量适配用世界子系统 Register、Unregister、Send、Sweep、NewChain。使用弱委托，按事件类型筛选，在 EndPlay 注销，数组换位后按句柄重新定位。每帧默认消费 256 条，单链 8192 次入队，总待处理 16384 条，上限外按 Dropped 统计。

新建以 InteractionBehavior 为父类的蓝图，给实例唯一 ID。重写 Execute，调用传入 Component 的 Adjust，Key 选 Grove.Attribute.Temperature，Amount 填 7，返回 Adjust 的结果。目标添加同名属性；通过规则引用新 ID。若做持续行为，设正 Lifetime，CanStart 做无副作用检查，Execute 开始，Update 读取 Age、Stacks、Cause，Ended 按 Cancelled 区分打断和自然结束，Cleanup 释放资源。C++ 对应重写 *_Implementation，原生清理可重写 Stop。不要缓存指向其他 Actor 的裸指针或直接执行共享模板。

## 迁移与边界

保留模块和反射路径。旧 BehaviorId 在 PostLoad 或解析时迁入 Actions 并开启 StopAfterMatch，旧本地数组在选择预设后仍保留。更新前备份，验证后在编辑器另存、重开。旧即时 Collapse 可保持 Lifetime=0；需要树干伤害时显式添加 Landed → Impact，原 Collapse 的 Radius 只保留兼容预览。二维查询忽略高度和遮挡。世界总线使用游戏时间，宿主可绑定 CanAdvance。无网络复制、预测、物理破坏、独立节点图或 GAS 依赖。

依赖见两个 Build.cs。运行时使用 Core、CoreUObject、Engine、GameplayTags、Niagara。编辑器另外使用 Slate、UnrealEd、PropertyEditor、ToolMenus、AssetRegistry、AssetTools 等 UE 模块。包内含源码、描述、说明与 Tree、Presets、Presentation 下的 97 份资产。编译时使用本机引擎。
