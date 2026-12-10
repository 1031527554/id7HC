# 发布说明（面向车主与维护者）

这份文档回答四件事：**本仓库发布什么、不发布什么、为什么**；**上游参考仓库怎么取回**（克隆命令 + commit + 许可）；
当前的**测试阶段**边界；以及**发布前必须过的自检清单**。

> **一句话**：本仓库**只发布源码与文档** —— 去掉上游克隆、`oracle/` 工作区、构建产物与打包进来的 JDK 之后，
> 实际可发布内容约 **4.59 MB**（精确值见 §1.2 末尾）。那些被排除的东西合计约 **666 MB**。

## 1. 发布包含什么 / 不包含什么

### 1.1 包含（随本仓库发布）

| 路径 | 内容 |
|---|---|
| `native/hicar7-recv/src/`、`tests/`、`systemd/`、工具脚本 | 车机侧服务源码（C++17）与其测试（**不含 `build/`**） |
| `apps/hicar7_app/` | OAP 应用源码（Node 8 兼容）、`mgu-app.json`、`package/`、`test/`、`LICENSE`、`NOTICE` |
| `tools/build/`、`tools/app/`、`tools/pack/`、`tools/docs/`、`tools/car/`、`tools/vectors/` | 全部 harness 与打包（**不含 `tools/target-build/out/` 与 `tools/pack/out/`**） |
| `docs/` | 设计与结论、上车操作单、逐片台账、以及本文 |
| `recon/` | 上游勘察与方案比较笔记 |
| `catalog.json`、`mgu-repo.json`、`component.json` 等清单 | mgu-store 的包格式文件（**纯数据**，不构成链接或合并） |
| `README.md`、`THIRD_PARTY_NOTICES.md`、`LICENSE`、`.gitignore` | 入口文档、第三方许可说明、主许可、忽略规则 |

### 1.2 不包含（**绝不入库**，规则写在 `.gitignore` 里）

| 排除项 | 体积 | 为什么排除 | 怎么取回 |
|---|---|---|---|
| `src/`（6 个上游克隆） | 约 139.5 MB | 只读参考；各自带 `.git`、**许可各不相同**（含 **PolyForm Strict**，明确禁止再分发），不能随本仓库发布 | §2 的克隆命令 |
| `oracle/` | 约 342.4 MB | 取证工作区：Eclipse Temurin JDK 17.0.21.1+2（约 317.3 MB）、`scratch/OpenHC` 副本（约 24.9 MB）、`vectors/`、`gen/`、`scripts/` | §4 |
| `native/hicar7-recv/build/` | 约 146.9 MB | 交叉编译产物，可复现生成 | 跑 `tools/build` 里的构建脚本 |
| `tools/target-build/out/` | 约 35.5 MB | 同上（zig 交叉编译试验产物） | 同上 |
| `tools/pack/out/`、`dist/` | 约 1.1 MB | 打包中间产物与 `.tgz`，随版本重新生成 | `tools/pack/make-dist.ps1` |
| `/build/` | 约 0.7 MB | 文档配图的中间产物（`build/effect-images/`） | 见 `docs/images/README.md` 的复现命令 |

**可发布内容** = 全仓 703,212,198 B − 被排除 698,394,735 B = **4,817,463 B（约 4.59 MB）**。

> 忽略规则的形状很重要：`/src/`、`/oracle/`、`/build/`、`/dist/` 都**必须带前导斜杠**。
> 写成 `src/` 会连 `apps/hicar7_app/src/` 一起忽略掉，写成 `build/` 会连 `tools/build/`（我们的构建 harness）一起忽略掉。
> 验证方法见 §6。

### 1.3 特别说明：为什么把 `src/car-apps` 排除在外

`src/car-apps` 是 **PolyForm Strict License 1.0.0**（见 `src/car-apps/LICENSE.md`）：**允许自用安装，
但明确禁止再分发、禁止修改、禁止做衍生作品**。

⇒ 它**只能作为外部线索**：读一读别人怎么做的、在 issue 里讨论。
**绝不能**把它的代码复制进本项目，也**不能**随本仓库再分发。

**本仓库里没有任何来自 car-apps 的代码。** 如果将来要参考它的思路，请**自己重写**，
并在提交信息里写清"思路来自 X，实现自写"。

## 2. 上游参考仓库：克隆命令 + commit + 许可

> **所有克隆都钉在下面的 commit 上。** 不要用分支 HEAD —— 否则文档里"上游零改动"的说法会失效，
> 行为对齐也无从复核。

| 目录 | URL（`git remote get-url origin` 的真实值） | commit | 许可 |
|---|---|---|---|
| `src/mgu-store` | https://github.com/robertnisipeanu/mgu-store | `92de68e` | **GPL-3.0-or-later** |
| `src/OpenHC` | https://github.com/GGBondLab/OpenHC | `5acc74f` | **GPL-3.0-only** |
| `src/idrive-apps` | https://github.com/robertnisipeanu/idrive-apps | `b0f8237` | **GPL-3.0** |
| `src/idrive7-apps` | https://github.com/cauliflowermossgrape/idrive7-apps | `527e9b2` | **MIT** |
| `src/idrive7-system-monitor` | https://github.com/hexlay/idrive7-system-monitor | `145ca1f` | **GPL-3.0 + MIT**（两种都在，见其 `LICENSE` 与各子目录） |
| `src/car-apps` | https://github.com/IterioDev/car-apps | `f6e2b75` | **PolyForm Strict 1.0.0**（禁止再分发 / 衍生 —— **只作线索，勿取代码**） |

```sh
# 在仓库根目录执行。把 <dir> 与 <url> 换成上表对应值。
git clone <url> src/<dir>
git -C src/<dir> checkout <commit>
git -C src/<dir> status --porcelain     # 必须是空输出：上游零改动 ✓
```

**关于渲染器客户端的一处提醒**：`apps/hicar7_app/lib/mgu_render_client.js` 的**源头**是
`src/idrive7-apps` 的 `kit/runtime/renderd.js`（MIT）；该文件自己的注释里把作者记作 "IterioDev"，
而 `LICENSE` 的版权行是 `cauliflowermossgrape`，克隆的 remote 也是
`cauliflowermossgrape/idrive7-apps` —— 三个说法指的是同一份 MIT 代码。它随后被 mgu-store
收编并继续开发（mgu-store 仍把它列为 MIT），**最后又经本项目修改**。
来源链、改动清单与完整 MIT 文本见 [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md)。

## 3. `oracle/` 工作区怎么重建

`oracle/` 是 M1 黄金向量取证的工作区，结构如下：

| 子目录 | 内容 |
|---|---|
| `oracle/jdk/jdk-17.0.21.1+2/` | **Eclipse Temurin JDK 17.0.21.1+2**（免安装 tarball 解出来的，没用 apt、没改系统包管理器） |
| `oracle/scratch/OpenHC/` | OpenHC 的一份可写副本（上游 clone 本身保持只读） |
| `oracle/vectors/` | 生成的交叉向量 |
| `oracle/gen/`、`oracle/scripts/` | 生成器与 `00`–`06` 号脚本（脚本按 `oracle/jdk/jdk-17*` 找 JDK） |

重建步骤：

1. 从 **Adoptium / Eclipse Temurin** 取 **JDK 17.0.21.1+2** 的免安装 tarball
   （发布页：<https://adoptium.net/temurin/releases/?version=17>），解到 `oracle/jdk/`；
   > 仓库里**没有记录**当初那个 tarball 的直链 —— 只记了版本号与解出来的目录名
   > `jdk-17.0.21.1+2`。直链会随 Adoptium 的发布滚动，所以这里只给发布页，请按版本号挑。
2. 按 §2 克隆 `src/OpenHC`（`5acc74f`），把它复制到 `oracle/scratch/OpenHC` 作为可写副本；
3. 依次跑 `oracle/scripts/00-setup-scratch.sh` → `06-facts.sh`（脚本里 `W=` 那一行要改成**你自己的**仓库路径）。

当时的完整结论留在 [`oracle-report.md`](oracle-report.md)（**历史记录**：`oracle/` 不入库）。

## 4. 测试阶段声明

**当前是还没完成验收的测试版。** 已经验证与**还没验证**的边界，README 顶部那段表格列了全表；
这里只补几条与"发布"直接相关的：

- **离车可复跑的**：C++ 单测 + 协议向量回放、应用套件、装机干跑、链接干跑、文档一致性检查
  —— 命令都在 [`../README.md`](../README.md) 的"离车快速验证"一节。
- **真车上做过的**：2026-11-27 / 2026-11-30 / 2026-12-04 三轮**只读**核对（环境、防火墙、VA-API、
  音频通路、无线占用、CarPlay 占用）。**没有在真车上安装过、没有投过屏、没有出过声、没有起过热点。**
- **`--video 1920 720 60` 画质档**：离车支持，真车待验。
- **新加入的"应用内查看日志"**：这是**新加功能，真车待验**。离车侧已有用例与端到端判据
  （接口形状见 [`app-shell.md`](app-shell.md) §3，车上判据见 [`on-car-runbook.md`](on-car-runbook.md) §7），
  但浮层在真车屏幕上的手感、以及日志容量是否够用，都还没在车上验证过。

⇒ 所以：**欢迎安装，但请按 [`on-car-runbook.md`](on-car-runbook.md) 一条条走**，并把手上的失败当"预期内的未验收"，
而不是"你装错了"。每条判据旁边都写了"什么算假通过"。

## 5. Store 发布步骤

> **本节是框架**：`catalog` release 的建立与脚本改动由维护者负责；这里只把**接口形状与判据**写清楚，
> 方便车主自己发布或排错。**不要**为了发布去改 `catalog.json` 之外的东西。

### 5.1 装之前，车机上必须具备

| 前提 | 为什么 | 本车实测 |
|---|---|---|
| `mgu-deploy` ≥ **0.7.0** | 我们的 tool 条目声明了 `requires` | 车上现成 **0.8.36** ✓ |
| 一个提供 `renderer` 能力的工具（版本须 **≥ `mgu-render 0.6.26`**） | 应用声明了 `mguNeeds: ["renderer"]`，缺提供者 Store 会直接拒绝；`0.6.26` 是**功能门槛**（NV12/整屏触摸区/多指/`alive()` 分别在 ≥0.6.24/≥0.6.25/≥0.6.21/≥0.6.26 才有） | 车上 **0.6.26** ✓，`probe-readonly.sh` 的「前置能力 · renderer」段给结论 |

> ⚠️ **更正（2026-12-10）**：本表以前写"上游在 **0.6.29** 才加上 `mguProvides: "renderer"`，更旧会被拒"✗ ——
> 那是**浅克隆**造成的误读。上游**全量**历史里 `mgu-render/component.json` 从第一个提交（`e9da2bd`，0.3.0，
> 2026-10-27）就有 `mguProvides: "renderer"`（0.6.12/0.6.25/0.6.26 全都有）；与能力声明配套的**安装端**支持是
> **mgu-deploy/mgu-updater `0.4.0`**（`deploy/CHANGELOG.md`），实车 0.8.36 ✓ 满足。⇒ **不需要为了"能力声明"去升级渲染器**。

缺任何一条，Store 会**直接拒绝**安装 —— 这不是我们的 bug，是前置没满足。

### 5.2 两种可行的源形态（二选一）

**形态 1 —— HTTPS 源（最省事，`catalog.json` 保持现状即可）**

源字符串填 **`catalog.json` 的绝对 URL**，产物与它**同目录 / 同 release** —— 因为 `artifact.url`
会**相对 `catalog.json` 的 URL 解析**。两种等价写法：

- GitHub Release 资产：
  `https://github.com/<owner>/<repo>/releases/download/catalog/catalog.json`
  ⇒ 产物自动解析为 `…/releases/download/catalog/hicar7-recv@0.1.2.tgz` ✓
- 任意 HTTPS 静态主机：把 `dist/`（`catalog.json` + 两个 `.tgz` **并排**）原样放上去，
  源填 `https://<host>/<路径>/catalog.json` ✓

**形态 2 —— GitHub 仓库源 + 在 Store 里选 Releases 通道**

- **必须**把 `catalog.json` 里两个 `artifact.url` 改成**绝对地址**：
  `https://github.com/<owner>/<repo>/releases/download/<tag>/<name>`
  —— 该通道**原样使用** `url`，**裸文件名会失败** ✗；
- 建一个 tag 为 **`catalog`** 的 Release，资产放 `catalog.json` + 两个 `.tgz`（**资产名与 `catalog.json`
  里的 `name` 一致**）；
- Store 里源字符串填 **`<owner>/<repo>`**（或 `https://github.com/<owner>/<repo>`），
  出现选单后**选 `Releases`**。

> **源字符串与通道选单**这两处是上游行为，已在 `src/mgu-store` 的源码里核实（**只读参考，不入库**）；
> 细节可对照 `src/mgu-store/docs/PUBLISHING.md` 与 `src/mgu-store/deploy/`。

### 5.3 明确**不要**选"分支 / branch"通道 ✗

我们 `mgu-repo.json` 的 tool 条目带 `service` 块，**分支通道**会去找 `<path>/hicar7-recv`
（也就是 `native/hicar7-recv/hicar7-recv`），而我们的二进制在 `native/hicar7-recv/build/`
（而且 `build/` **不入库**）⇒ 必然报 **`is missing`**。

**本仓库当前只支持 §5.2 的两种源形态，不要选分支。**

### 5.4 校验语义（排错时先看这里）

`catalog.json` 的条目必须满足：

- `name` 等于 **`<id>@<version>.tgz`**；
- `sha256` 是 **64 位小写 hex**；
- `size > 0`。

下载之后 Store **会再比对 `size` + `sha256`**，不符就**硬拒绝安装**，报
`download does not match the catalog (size or sha256)`。

`dist/` 里现成的两个产物（**由维护者在打包时刷新**）：

| 产物 | 文件名 | 字节 | sha256 |
|---|---|---|---|
| tool 包 | `hicar7-recv@0.1.2.tgz` | 940775 字节 | `2ef7458e…` |
| 应用包 | `hicar7_app@0.1.2.tgz` | 127718 字节 | `9599c06b…` |

### 5.5 本仓库的实际取值（2026-12-04 起）

本仓库已经按 **形态 2** 落地，真实值是：

| 项 | 值 |
|---|---|
| GitHub 仓库（源字符串） | **`1031527554/id7HC`**（也可填 `https://github.com/1031527554/id7HC`）|
| Release tag | **`catalog`** |
| 两个 `artifact.url` | `https://github.com/1031527554/id7HC/releases/download/catalog/<name>` |

⇒ 车机里 **Store → Add source 填 `1031527554/id7HC` → 选 `Releases`** 即可 ✓。

要换 owner/repo/tag（例如 fork 到别处）就重跑：

```sh
node tools/pack/set-release-urls.js --owner <owner> --repo <repo> --tag <tag> --apply
node tools/pack/sync-catalog.js && node tools/pack/check-repo-layout.js
```
（形态 1 则跑 `set-release-urls.js --bare --apply` 切回裸文件名；**该脚本由维护者维护** ✓）

**改完必须跑这两条**（退出码即结论）：

```sh
node tools/pack/validate-catalog.js      # catalog ↔ 产物：size 与 sha256 必须一致
node tools/pack/check-repo-layout.js     # 发布布局：schema、条目字段、url 形态、产物在 dist/
```

> **注意**：发布成"源"时，请把 `dist/` 里的产物与 `catalog.json` 放进**同一个目录** ——
> 拿任一边单独当源都会缺东西。

### 5.6 发布**后**验证（必须用公开 URL 跑一遍）

`validate-catalog.js` 只核对**本地** `dist/`；车机走的是 **HTTPS**（catalog 从 Release 下来 → 按 `artifact.url`
下载产物 → 核对 size+sha256）。**任何一环出错都只会在车上才暴露** ✗ ⇒ 发布后必须用公开 URL 验一遍：

```sh
node tools/pack/verify-store-source.js      # 判据 = 退出码；预期 "10 checks, 0 failures"
```

它会：① 从产物 URL 反推同目录的 `catalog.json` 并下载，与本地**逐字节**比对；② 按 `artifact.url`
（绝对地址）下载每个产物，核对 **HTTP 200 + size + sha256**。**只用公开 URL、不带任何凭据** ✓。
（本仓库 2026-12-04 实测：**10/10**，另有一份更细的 PowerShell 版在发布当时跑出 **15/15**。）

**2026-12-10 重新发布 0.1.2 的实测记录**（判据 = 退出码，输出原样）：

```
ok   catalog 有组件
ok   catalog 是 Release 绝对地址形态（GitHub 源 + Store 里选 Releases 的前提）
ok   公开的 catalog.json 可下载（HTTP 200）
ok   公开 catalog 与本地逐字节一致（sha256）
ok   hicar7-recv 产物公开可下载（HTTP 200） / size 一致 / sha256 一致
ok   hicar7_app  产物公开可下载（HTTP 200） / size 一致 / sha256 一致
verify-store-source: 10 checks, 0 failures
```

**换资产的实际顺序**（**顺序有讲究**：catalog 里 `artifact.url` 带**版本号**，所以"先传新产物、后换 catalog、
最后删旧资产"这个窗口内 Store 拉到的是**仍然自洽**的旧一组 ✓；反过来先换 catalog 就会指向还不存在的资产 ✗）：

1. 传 `hicar7-recv@0.1.2.tgz`、`hicar7_app@0.1.2.tgz`（`POST /releases/<id>/assets?name=…`）；
2. 删掉旧的 `catalog.json` 资产 → 传新的同名资产（**同名资产不能覆盖，只能先删后传** ✓）；
3. 删掉 `@0.1.1` 的两个旧资产；
4. `PATCH /releases/<id>` 更新说明（`name` / `body`）。

> **凭据怎么给**：以上四步都需要一个**带 `repo` 作用域**的令牌（本机已登记的那份作用域是 `gist, repo, workflow` ✓）。
> 把它放进 curl 的临时配置文件（`chmod 600`）、**不要**出现在命令行里（会进 shell 历史与 `ps` ✗），用完即删；
> 也不要把它写进本仓库（`.gitignore` 里没有、也不该有这种文件的位置 ✓）。

## 6. 发布前自检清单

逐条都要**有原始输出**，不能只看"我记得改过了"。

### 6.1 PII 归零（**必须 0 命中**）

在仓库根跑（`src/` 与 `oracle/` **不参与**本仓库的公开面，见 §1.2，所以单独看）：

```powershell
# ① 公开发布面（README / docs / apps / tools / native 源码 …）：必须 0 命中。
#    ⚠️ 模式清单**故意不写在本仓库里** —— 写进来它自己就成了一条命中 ✗。
#    清单在仓库外的私有笔记里：$env:USERPROFILE\.config\hicar7\pii-patterns.txt
$pat = (Get-Content (Join-Path $env:USERPROFILE '.config\hicar7\pii-patterns.txt') -Raw).Trim()
Get-ChildItem -Recurse -File |
  Where-Object { $_.FullName -notmatch '\\(src|oracle|\.git)\\' -and $_.Length -lt 5MB } |
  Select-String -Pattern $pat
# 期望：没有输出

# ② 已知的、**不阻塞**的例外（都"不入库"或不属于公开面），列出来是为了别把漏扫当干净：
#    · src/** 与 oracle/** —— 上游自带的本机路径（.gradle 缓存、脚本里的仓库路径）；
#    · native/hicar7-recv/build/** 与 tools/target-build/out/** —— 二进制/日志里的构建机路径，
#      已被 .gitignore 排除；
#    · tools/ 里那几个脚本已改成**相对推导 / `$HOME` + 通配**（2026-12-04 修完，① 现在应为 0 命中）✓
```

> **发布面里有一处"故意带出去"的东西** ✓：`hicar7-recv@0.1.2.tgz` **内含身份文件 `openhc-identity.json`**
> （装机后自动落到 `/var/opt/hicar7-recv/current/openhc-identity.json`，`0600`；⚠️ 在 `current/` 下，
> 2026-12-10 更正 —— 随包文件都进 `versions/<版本>/`）。它**不在仓库里** —— 是打包时从仓库外
> **暂存**进组件目录、打完立刻删掉（`tools/pack/make-dist.ps1`），而且它取自**公开的 OpenHC APK**
> ⇒ **不构成新增泄露** ✓；若不想让它随公开包走，就别把含身份的 tool 包传到公开 Release（改为私下交付）✓。
> 细节见 [runbook-mgu.md](runbook-mgu.md) §2.2 与 [packaging.md](packaging.md) §6。

> 真值（脱敏前是什么、被换成了哪个占位）记在**仓库之外**：
> `C:\Users\<本机用户目录>\.config\hicar7\local-only-notes.md`。**不要提交那个文件。**

### 6.2 `.gitignore` 真的生效

`/src/`、`/oracle/`、`/build/`、`/dist/` 都是**根级**规则；`tools/build/` 与 `apps/hicar7_app/src/`
**必须仍然可发布**。验证方法（在一个临时目录里造同名路径，用 `git check-ignore -v` 看规则命中）：

```sh
git init <临时目录> && cp .gitignore <临时目录>/
git -C <临时目录> check-ignore -v -- src/mgu-store/x.txt            # 期望命中 /src/
git -C <临时目录> check-ignore -v -- tools/build/isolated.sh        # 期望**不**命中
git -C <临时目录> check-ignore -v -- apps/hicar7_app/src/app.js     # 期望**不**命中
```

另外确认那条**危险的否定行**不在文件里（它会把 `test/` 下的身份文件重新纳入跟踪）：

```powershell
Select-String -Path .gitignore -Pattern '^!'      # 期望：没有输出
```

### 6.3 许可文本齐全

- 根 `LICENSE`（GPL-3.0）在 ✓；
- [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md) 覆盖每一处第三方来源，且**都写清了
  "来自哪、什么许可、改没改、改了什么"** ✓；
- **MIT 全文在仓库里给全了**（`THIRD_PARTY_NOTICES.md` 末尾两段）✓；
- **应用包内**：`apps/hicar7_app/LICENSE` + `apps/hicar7_app/NOTICE`，且 **`NOTICE` 是自足的**
  （渲染器客户端的 MIT 全文就在 `NOTICE` 里，不依赖包外文件）✓；
- 打包后抽查一次包内容：

```sh
tar -tzf dist/hicar7_app@0.1.2.tgz | grep -E 'LICENSE|NOTICE'
```

### 6.4 文档无死链 + 口径一致

```sh
node tools/docs/check-doc-consistency.js      # 期望：打印 0 failures
```

- **文档份数会随新增文档变化**，所以判据看 `0 failures`，不要盯死某个份数。
- 另外扫一遍 markdown 的**相对链接目标**是否存在 —— 曾经 `docs/dmsdp.md` 里有 11 条多写了一层
  `../` 的死链（写成 `../../native/...`，实际文件在 `../native/...`），现已修 ✓。

### 6.5 上游仍然零改动

```sh
git -C src/OpenHC status --porcelain
git -C src/mgu-store status --porcelain
```

### 6.6 发布内容不含二进制与产物

```sh
git status --porcelain --ignored | grep -E 'dist/|build/|oracle/|src/'
```

看到它们出现在 **ignored** 一侧才算对 ✓。
