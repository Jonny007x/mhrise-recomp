#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Xiaomi 13 MHRise NSP 重导入端到端驱动脚本（无需大模型盯屏）。

流程：初始化（清旧产物，只留 NSP+keys）→ 解锁屏幕 → 启动 SetupActivity →
UI 自动选密钥/NSP 并开始导入 → 每 5 秒轮询进度直到 RESULT → md5 硬校验。

用法（在仓库任意目录）：
  python tools/xiaomi_import.py                     # 默认全流程：init + 导入 + 默认两项 md5 校验
  python tools/xiaomi_import.py --reboot            # 先重启手机（FUSE 中毒后的唯一可靠修复）
  python tools/xiaomi_import.py --skip-init         # 不清数据，直接导入
  python tools/xiaomi_import.py --no-verify         # 跳过 md5 校验
  python tools/xiaomi_import.py --device SERIAL --pin 1234 --max-wait 2700

教训内嵌（2026-12-04）：
  - init 必须走 FUSE 路径（/storage/emulated/0/...）删除，走底层路径（/data/media/0/...）
    root 删除 app 曾写过的文件会污染 FUSE dentry，app 之后无法写入（重启才能解）。
  - 等待循环固定 5 秒一轮，实时打印进度。
  - 只用 uiautomator dump 定位控件，不截图。
"""
import argparse
import subprocess
import sys
import time
import xml.etree.ElementTree as ET

# ---- 默认参数（小米13 / fuxi，2026-12-04 实测） ----
DEV = "e30eaef5"
PIN = "110555"
PKG = "io.github.iamwilmar.mhriseport"
SETUP = PKG + "/.SetupActivity"
UI_DUMP = "/storage/emulated/0/window_dump.xml"
LOG = "/data/media/0/import_log.txt"
PROG = "/data/media/0/import_progress.txt"
# NIER_DATA 里的 NSP（选择器导航目标）
NSP_DIR = "nsp_test"
KEY_NAME = "hb.keys"
NSP_NAMES = ["MHRise-base-v0.nsp", "update.nsp"]
# md5 硬校验（一加13 真机 ground truth；base 文件修复前后都不变，patch_001 才是 BKTR 修复的判据）
DEFAULT_VERIFY = {
    "/data/media/0/romfs/re_chunk_000.pak": "0d460d440a3a2afddbc78760a582e84d",
    "/data/media/0/romfs/re_chunk_000.pak.patch_001.pak": "7f00b7da5e7466e07dad73e6525b6a43",
}

G = argparse.Namespace()  # 填充后的全局配置


def sh(cmd, timeout=60):
    """adb shell（非 root）。"""
    r = subprocess.run(["adb", "-s", G.device, "shell", cmd],
                       capture_output=True, text=True, timeout=timeout)
    return r.stdout


def su(cmd, timeout=120, retries=3):
    """root shell；刚开机 su daemon 可能未就绪，空输出时重试。"""
    for i in range(retries):
        out = sh("su -c '%s'" % cmd, timeout)
        if out.strip():
            return out
        time.sleep(5)
    return out


def log(msg):
    print("[%s] %s" % (time.strftime("%H:%M:%S"), msg), flush=True)


def die(msg):
    log("FATAL: " + msg)
    sys.exit(1)


# ---------------- UI 基元 ----------------

def dump_ui():
    sh("uiautomator dump %s" % UI_DUMP)
    xml = su("cat %s" % UI_DUMP)
    if "<hierarchy" not in xml:
        return None
    try:
        return ET.fromstring(xml)
    except ET.ParseError:
        return None


def find_bounds(root, text, idx=0):
    """返回包含 text 的第 idx 个节点的 bounds (x1,y1,x2,y2)，找不到返回 None。
    优先匹配 clickable=true 的节点（避免点到含相同文字的说明文本）。"""
    if root is None:
        return None
    import re
    hits, hits_clickable = [], []
    for n in root.iter("node"):
        t = n.get("text", "")
        if text in t:
            mm = re.match(r"\[(\d+),(\d+)\]\[(\d+),(\d+)\]", n.get("bounds", ""))
            if mm:
                b = tuple(int(x) for x in mm.groups())
                (hits_clickable if n.get("clickable") == "true" else hits).append(b)
    hits = hits_clickable or hits
    return hits[idx] if idx < len(hits) else None


def tap(x, y):
    sh("input tap %d %d" % (x, y))


def tap_text(text, idx=0, timeout_s=20):
    """等待并点击包含 text 的控件。"""
    end = time.time() + timeout_s
    while time.time() < end:
        b = find_bounds(dump_ui(), text, idx)
        if b:
            tap((b[0] + b[2]) // 2, (b[1] + b[3]) // 2)
            return True
        time.sleep(1)
    return False


def wait_text(text, timeout_s=20):
    end = time.time() + timeout_s
    while time.time() < end:
        if find_bounds(dump_ui(), text) is not None:
            return True
        time.sleep(1)
    return False


def scroll_to_text(text, max_scrolls=8):
    """在列表里向下滚动查找 text。"""
    for i in range(max_scrolls):
        b = find_bounds(dump_ui(), text)
        if b:
            return b
        sh("input swipe 1250 800 1250 300 300")
        time.sleep(1.5)
    return None


def open_picker_dir():
    """文件选择器：进 内部共享存储 -> nsp_test。"""
    if not tap_text("内部共享存储", timeout_s=15):
        die("选择器里找不到 内部共享存储空间")
    time.sleep(2)
    b = scroll_to_text(NSP_DIR)
    if not b:
        die("选择器里滚动找不到 %s 文件夹" % NSP_DIR)
    tap((b[0] + b[2]) // 2, (b[1] + b[3]) // 2)
    time.sleep(2)


# ---------------- 步骤 ----------------

def do_init():
    log("init: 清空已解压产物（FUSE 路径删除，避免污染 dentry）")
    out = ""
    for i in range(3):
        out = su("rm -rf /storage/emulated/0/romfs /storage/emulated/0/exefs "
                 "/storage/emulated/0/aoc /storage/emulated/0/import_log.txt "
                 "/storage/emulated/0/import_progress.txt && echo INIT_OK")
        if "INIT_OK" in out:
            break
        log("init 第 %d 次失败（su 未就绪？），5 秒后重试" % (i + 1))
        time.sleep(5)
    if "INIT_OK" not in out:
        die("init 清理失败: %s" % out.strip())
    left = su("ls /storage/emulated/0/%s/ | grep -iE 'nsp|keys'" % NSP_DIR)
    log("init 完成，保留文件: %s" % " ".join(left.split()))


def do_reboot():
    log("reboot: 重启手机")
    sh("reboot")
    # 等 adb 回来
    for i in range(60):
        time.sleep(5)
        r = subprocess.run(["adb", "-s", G.device, "get-state"],
                           capture_output=True, text=True)
        if r.stdout.strip() == "device":
            log("adb 已回连（第 %d 轮）" % (i + 1))
            break
    else:
        die("重启后 adb 90 秒未回连")
    # 等开机完成
    for i in range(24):
        if "1" in sh("getprop sys.boot_completed").strip():
            log("系统启动完成")
            break
        time.sleep(5)
    time.sleep(5)


def do_unlock():
    sh("input keyevent KEYCODE_WAKEUP")
    time.sleep(2)
    focus = sh("dumpsys window | grep mCurrentFocus")
    if "Keyguard" not in focus and "keyguard" not in focus.lower():
        log("屏幕未锁定，跳过解锁")
        return
    sh("input keyevent 82")
    time.sleep(1)
    sh("input swipe 540 2000 540 800 200")  # 上滑出 PIN 输入
    time.sleep(2)
    sh("input text %s" % G.pin)
    time.sleep(1)
    sh("input keyevent 66")
    time.sleep(3)
    focus = sh("dumpsys window | grep mCurrentFocus")
    if "Keyguard" in focus:
        die("PIN 解锁失败，请手动解锁后重跑")
    log("PIN 解锁成功")
    # 防止导入中途锁屏
    sh("svc power stayon usb")
    log("已设置 stayon usb（导入期间不息屏）")


def do_import():
    log("启动 app")
    su("am force-stop %s" % PKG)
    time.sleep(2)
    sh("am start -n %s" % SETUP)
    if not wait_text("从 NSP 导入", 25):
        die("SetupActivity 未出现（检查 app 是否被系统拦启）")
    time.sleep(1)

    log("进入 从 NSP 导入")
    if not tap_text("从 NSP 导入"):
        die("找不到 从 NSP 导入 按钮")
    if not wait_text("选择密钥文件", 15):
        die("导入页未出现")

    # 密钥文件（app 重启后选择会清空，重选一次；已选时会直接跳过）
    if find_bounds(dump_ui(), "尚未选择密钥文件") is not None:
        log("选择密钥文件")
        tap_text("选择密钥文件")
        time.sleep(3)
        open_picker_dir()
        b = scroll_to_text(KEY_NAME)
        if not b:
            die("找不到 %s" % KEY_NAME)
        tap((b[0] + b[2]) // 2, (b[1] + b[3]) // 2)
        time.sleep(2)
        if not wait_text(KEY_NAME, 10):
            die("密钥选择后未回显")
        log("密钥已选: %s" % KEY_NAME)
    else:
        log("密钥已是选中状态")

    # NSP 文件
    if find_bounds(dump_ui(), "尚未选择 NSP 文件") is not None:
        log("选择 NSP 文件")
        tap_text("选择 NSP 文件")
        time.sleep(3)
        open_picker_dir()
        for name in NSP_NAMES:
            b = scroll_to_text(name)
            if not b:
                die("找不到 %s" % name)
            tap((b[0] + b[2]) // 2, (b[1] + b[3]) // 2)
            time.sleep(1.5)
            log("已勾选 %s" % name)
        if not tap_text("完成", timeout_s=10):
            die("选择器没有 完成 按钮")
        time.sleep(2)
    else:
        log("NSP 已是选中状态")

    # 确认三项齐了
    for t in (KEY_NAME, NSP_NAMES[0], NSP_NAMES[1]):
        if find_bounds(dump_ui(), t) is None:
            die("导入页缺少所选文件回显: %s" % t)

    log("点击 开始导入")
    if not tap_text("开始导入"):
        die("找不到 开始导入 按钮")


def do_monitor():
    log("开始轮询导入进度（每 5 秒）")
    start = time.time()
    result = None
    while time.time() - start < G.max_wait:
        time.sleep(5)
        prog = su("tail -c 400 %s 2>/dev/null" % PROG).strip().replace("\n", " | ")
        tail = su("tail -c 800 %s 2>/dev/null" % LOG).strip()
        elapsed = int(time.time() - start)
        last = prog[-120:] if prog else "(no progress)"
        print("[%3ds] %s" % (elapsed, last), flush=True)
        if "RESULT:" in tail:
            for line in tail.splitlines():
                if line.startswith("RESULT:"):
                    result = line.strip()
            if result:
                break
    if not result:
        die("导入超时（%ds）无 RESULT" % G.max_wait)
    log("导入结束: %s" % result)
    return "OK" in result


def do_verify():
    ok = True
    targets = {} if G.no_verify else dict(DEFAULT_VERIFY)
    targets.update(G.verify)
    for path, want in targets.items():
        out = su("md5sum %s" % path).strip()
        got = out.split()[0] if out else "(missing)"
        mark = "MATCH" if got == want else "DIFF"
        if got != want:
            ok = False
        log("verify %-55s %s  expect=%s  %s" % (path.split("/")[-1], got, want, mark))
    sh("svc power stayon false")
    return ok


def main():
    ap = argparse.ArgumentParser(description="小米13 MHRise NSP 重导入驱动")
    ap.add_argument("--device", default=DEV)
    ap.add_argument("--pin", default=PIN)
    ap.add_argument("--reboot", action="store_true", help="先重启手机")
    ap.add_argument("--skip-init", action="store_true")
    ap.add_argument("--no-verify", action="store_true")
    ap.add_argument("--max-wait", type=int, default=2700, help="导入轮询上限秒数")
    ap.add_argument("--verify", action="append", default=[],
                    metavar="PATH=MD5", help="追加 md5 校验项")
    a = ap.parse_args()
    G.device, G.pin, G.max_wait = a.device, a.pin, a.max_wait
    G.no_verify = a.no_verify
    G.verify = dict((p.split("=", 1)[0], p.split("=", 1)[1]) for p in a.verify)

    if a.reboot:
        do_reboot()
    if not a.skip_init:
        do_init()
    do_unlock()
    do_import()
    ok = do_monitor()
    ok = do_verify() and ok
    log("==== 总结果: %s ====" % ("PASS" if ok else "FAIL"))
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
