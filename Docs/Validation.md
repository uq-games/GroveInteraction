# 1.4.0 · 实测与复现

UE 5.9.0，Win64 Development，D3D12，单机。下方截图来自 UE 视口和运行画面。编辑器验收采用自动化操作与 Slate 采样，影片包含剪辑、减速与后配音效。

## 两条回归路径

| 同一根网格有两种材质 | 移除网格后重建 |
|---|---|
| ![保留遮罩树冠与炭化树干](Media/Masked.jpg) | ![局部空间三向采样](Media/Reform.jpg) |
| 一棵 WestPine 上的不透明树干可炭化，遮罩树冠保留原材质。运行时还逐槽接管和释放外部 Overlay。 | 冰封石块在冲击时同时生成短时轮廓和重建代理。临时清空网格后两者都释放，恢复时只继续活动扫描。 |

[Compare 与 Film 实现](../Source/GroveInteraction/Private/PresentationProof.cpp) 覆盖材质冲突、移动中的局部命中点、模型重绑、空网格、清理和重复触发。Compare 在正常画质下运行。若关闭渲染，状态回归仍有意义，但无法检查可见表面。

![树干冲击和热区引燃](Media/Cascade.jpg)

在 [Grovewatch 展厅](https://github.com/uq-games/Grovewatch/releases/tag/v1.4.0) 中只向树发送一次输入。树干命中段内目标 1 次，段外 0 次，热区 10 拍，桶爆炸 3 次。复位后在 0.6 s 浇水，树干仍命中 1 次，热区和爆炸均为 0。

## 在独立宿主中复跑

1. 在仓库之外解压同一 Release 的 Canopy.zip，将 GroveInteraction.zip 解压到其 Plugins 目录。也可使用含本插件的 UE 5.9 空白 C++ 工程。
2. 使用 PowerShell 7，从克隆的插件仓库根运行以下命令。将路径替换为本机目录，关闭自己正在使用的测试宿主后再执行。

```powershell
./Tests/Verify.ps1 -Project 'D:/Canopy/Canopy.uproject' -EngineRoot 'D:/UE_5.9'
```

脚本核对 [97 个资产哈希](Assets.json)，禁用 Unity Build 编译，执行 Compare 与 Film，并把截图和日志写入测试宿主的 Saved/GroveChecks 独立子目录。已有匹配二进制时可传 -SkipBuild。Film 会在独立游戏世界创建测试模型并占用镜头。不要在正式游戏地图运行。

[完整游戏验证报告](https://github.com/uq-games/Grovewatch/blob/v1.4.0/Docs/GroveInteraction/V1.4-Report.zh-CN.md) 记录组合基线、五种入口、打包检查和性能限制。完整宿主还保留了 [原始素材生成和导入步骤](https://github.com/uq-games/Grovewatch/tree/v1.4.0/Scripts/Presentation)。

## 使用边界

- 普通静态网格为主要目标。清空网格不会暂停玩法。遮罩和透明槽保留原材质，不做逐叶冰壳。已有外部全局 Overlay 时让出表面层，粒子等独立模块仍可运行。
- 多个状态共享一份表面材质及通道。两套不同的自定义主材质同时写同一通道时，不提供任意着色器混合。复杂台阶上的地面提示可能穿插。
- 密集重叠物体的视听预算有限。查看 [性能采样](Performance.csv) 时注意质量档 0、1、2 对应关闭、低、默认。场景 0、1、2、3 对应空闲、10% 活动、全量短触发和密集持续。采样期间存在其它编译与录制负载，不能据此承诺目标帧率。
- 插件需要 UE 与 Niagara。只分发源代码与项目内容，运行 Win64 示例无需安装 UE。仓库未指定开源许可证。
