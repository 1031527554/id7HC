# hicar7_app — Store 可安装的应用壳（骨架）

这是 HiCar 车机端的 OAP 应用壳：连接页、连接码显示、设置、以及把画面交给
mgu-render 的视频通道、把触摸/旋钮取回来。

## 现在有什么

| 文件 | 作用 |
|---|---|
| [`mgu-app.json`](mgu-app.json) | 源码包清单：`tree: "package"`、模块入口 `src/app.js`、需要链的 oap-sdk 模块 |
| `package/package.json` | 包元数据：`main`、`mguHmi: ["ID7"]`、`oapAppSettings` |
| `package/rhmiData/application.json` | 应用与入口点声明（UUID、入口点、变体组） |
| [`src/app.js`](src/app.js) | 生命周期接线：初始化 → 连服务 + 连渲染器 → 入口点 → 关闭清理 |
| [`src/state.js`](src/state.js) | 连接状态机与渲染/输入策略（纯逻辑，可离线单测） |
| [`src/protocol.js`](src/protocol.js) | 与原生服务的行分隔 JSON 协议（编码/拆行/客户端） |
| [`src/renderer.js`](src/renderer.js) | mgu-render 接线（视频/触摸/控制器/活着） |
| `lib/mgu_render_client.js` | **IterioDev 的 MIT 客户端 + 我们的修改**（24,085 B，sha256 `07965fb5…`；来源链与改动清单见 [`../../THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md)、[`../../docs/publishing.md`](../../docs/publishing.md)） |
| `test/*.test.js` | 离线单元测试；实现与验证细节见 [`../../docs/app-shell.md`](../../docs/app-shell.md) |

离线自检：

```sh
node tools/app/check-node8.js     # 车机 Node 8.16.2 的语法/API 闸门
node tools/app/run-tests.js       # 单元测试 + modules 清单与磁盘一致性
```

## 还缺什么（必须在**实机**上补齐，本轮无法离线验证）

1. **`package/rhmiData/uiDescriptions/ID7/application.xml` 与 `uiDescription.json`**
   —— 这两个是**生成物**，不是手写的（上游同量级的文件约 9 KB / 25 KB）。
   上游做法：`idrive7-apps` 的 `kit/tools/build.py` 由 `apps/<id>/app.json` 生成整个 rhmiData。
   下一步要么复用该生成器，要么从我们自己应用的注册结构生成；**不要手抄别人的 uiDescription**。
2. **字符串与图标资源**：`package/rhmiData/variantGroups/Common/texts`（`SID_HICAR7_TITLE` 等）
   与 `.../images/hicar7_icon.png`（车机应用列表用 140×140 PNG）。
3. **`insertionStateId` 等菜单插入参数**：现在沿用上游示例值 20974，**必须在实机上确认**
   （由 app manager 注册与 HMI 菜单决定；错了会不显示 tile 或插到别人位置）。
4. **`npm-shrinkwrap.json`**：安装时 deploy 会在缺失时补一个空的，但发布前建议补上真实内容。

## 验证路径

- 离线：`mgu-repo.json` 能被读、`mgu-app.json` 字段齐全、打包成 `.tgz` 的布局正确（见 [`../../docs/packaging.md`](../../docs/packaging.md)）。
- 实机：装进车机后看 **tile 是否出现、入口点能否打开**；app manager 的注册是最终裁决。

## 许可

GPL-3.0-only。参考了 mgu-store 的 Store 应用（GPL-3.0-or-later）的**包结构**；其中
`lib/mgu_render_client.js` **既不是我们的原创、也不是"上游原样 vendored"** ✗ —— 它是
**MIT 的代码**（源头 `idrive7-apps` 的 `kit/runtime/renderd.js`，该仓库 remote 是
`cauliflowermossgrape/idrive7-apps`，文件注释里把作者记作 "IterioDev"），经 mgu-store 继续开发
（mgu-store 自己的 `THIRD_PARTY_NOTICES.md` 仍把该文件列为 **MIT**）之后，**再由本项目修改**
（去掉批量写路径与几个快速分支，**不改协议**）。来源链、改动清单与完整 MIT 文本见
[`../../THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md)；该 MIT 声明也随本包内的 `NOTICE`
一起给出 ✓（`NOTICE` 是自足的，不依赖包外文件）。其余为本项目自写。
