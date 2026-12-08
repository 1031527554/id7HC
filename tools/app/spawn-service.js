// spawn-service.js — 用"能跑起来的那条命令"启动**服务二进制**（离车/车机通用）。
//
// 背景（2026-12-08 车上实测 ✗→✓）：服务二进制的 `.interp` 必须是**车机上存在的加载器路径**，
// 车机（Yocto 系）实测只有 **`/lib/ld-linux-x86-64.so.2`**，所以构建默认用它
// （`build-service-zig.sh` 的 `-Wl,--dynamic-linker=/lib/ld-linux-x86-64.so.2`）。
// 但离车机（WSL/Ubuntu）通常**只有** `/lib64/ld-linux-x86-64.so.2` ✗ ⇒ 直接 spawn 会 ENOENT
// （shell 里就表现为 `…: not found`）。这不是产物问题，而是"同一份字节、两个不同的加载器布局" ✓。
//
// 做法：先试直接跑一个极廉价的子命令（`--version`）；不行就**显式用本机加载器**跑**同一份字节** ✓。
// 车机上第一条就成功（不会走回退）✓；两条都不行时，仍然直接把原命令交给调用方，让它看到真实错误 ✓。
'use strict';

const cp = require('child_process');
const fs = require('fs');

const LOCAL_LOADERS = [
  '/lib64/ld-linux-x86-64.so.2',
  '/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2',
];

function canRunDirectly(bin) {
  try {
    const r = cp.spawnSync(bin, ['--version'], { stdio: 'ignore', timeout: 10000 });
    return r.status === 0;
  } catch (err) {
    return false;
  }
}

/** spawn 服务二进制；返回 ChildProcess（stdout/stderr 与直接 spawn 一致 ✓） */
function spawnService(bin, args, options) {
  if (canRunDirectly(bin)) return cp.spawn(bin, args, options);
  for (const loader of LOCAL_LOADERS) {
    if (fs.existsSync(loader)) {
      // 用本机加载器跑同一份字节；args 原样透传 ✓
      return cp.spawn(loader, [bin].concat(args), options);
    }
  }
  return cp.spawn(bin, args, options);
}

/** spawnSync 版本（有的调用点只需要同步跑一次） */
function spawnServiceSync(bin, args, options) {
  if (canRunDirectly(bin)) return cp.spawnSync(bin, args, options);
  for (const loader of LOCAL_LOADERS) {
    if (fs.existsSync(loader)) return cp.spawnSync(loader, [bin].concat(args), options);
  }
  return cp.spawnSync(bin, args, options);
}

module.exports = { spawnService, spawnServiceSync };
