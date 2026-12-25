#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
西邮快递驿站智能调度系统 — 可视化 Web 界面本地服务（角色隔离版）
- 普通用户端：仅可查询本人待取件、凭取件码核对/出库、一键全取（隐私脱敏，不可见后台统计与全库数据）
- 管理员端：需工号密码登录（M1001 / admin2026），开放全站 KPI、货架全景、智能入库、优先调度、
  综合查询、一键升级加急、超期滞留排查、实时操作日志与堆/双哈希算法透视
"""

import json
import os
import secrets
import subprocess
import sys
import threading
import webbrowser
from datetime import datetime
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DATA_FILE = os.path.join(BASE_DIR, "data.txt")
WEB_DIR = os.path.join(BASE_DIR, "web")

MAX_SIZE = 1000
MAX_SF_SHELVES = 3
MAX_JD_SHELVES = 3
MAX_OTHER_SHELVES = 16
MAX_LAYER = 6
MAX_COL = 8
MAX_LARGE_COL = 4
HASH_BUCKETS = 257

ADMIN_USER = "M1001"
ADMIN_PASS = "admin2026"

COMPANY_NAMES = {1: "顺丰", 2: "京东", 3: "其他"}
ZONE_NAMES = {1: "小件区", 2: "大件区", 3: "加急专区"}


def shelf_limit(company: int) -> int:
    if company == 1:
        return MAX_SF_SHELVES
    if company == 2:
        return MAX_JD_SHELVES
    return MAX_OTHER_SHELVES


def djb2_hash(text: str) -> int:
    h = 5381
    for b in text.encode("utf-8"):
        h = (((h << 5) + h) + b) & 0xFFFFFFFF
    return h % HASH_BUCKETS


def mask_phone(phone: str) -> str:
    if len(phone) >= 7:
        return phone[:3] + "****" + phone[-4:]
    return phone


def is_higher_priority(a: dict, b: dict) -> bool:
    if a["is_urgent"] != b["is_urgent"]:
        return a["is_urgent"] > b["is_urgent"]
    return a["arrival_time"] < b["arrival_time"]


def format_pickup_code(company: int, area: int, layer: int, seq: int) -> str:
    if company == 1:
        return f"SF-{area}-{layer}-{seq:02d}"
    if company == 2:
        return f"JD-{area}-{layer}-{seq:02d}"
    return f"{area}-{layer}-{seq:02d}"


def sanitize_for_user(pkg: dict) -> dict:
    """普通用户视图：手机号脱敏，仅返回取件必要信息"""
    return {
        "id": pkg["id"],
        "recipient": pkg["recipient"],
        "phone_masked": mask_phone(pkg["phone"]),
        "pickup_code": pkg["pickup_code"],
        "arrival_time": pkg["arrival_time"],
        "is_urgent": pkg["is_urgent"],
        "zone": pkg["zone"],
        "company": pkg["company"],
        "area": pkg["area"],
        "layer": pkg["layer"],
        "col": pkg["col"],
    }


class StationEngine:
    """与 heap.c 保持完全一致的优先队列（数组二叉堆）+ 静态双哈希桶统计引擎"""

    def __init__(self):
        self.lock = threading.Lock()
        self.heap = []
        self.audit_logs = []
        self.admin_tokens = set()
        self.load()

    def _log_unlocked(self, actor: str, action: str, detail: str):
        self.audit_logs.insert(
            0,
            {
                "time": datetime.now().strftime("%H:%M:%S"),
                "actor": actor,
                "action": action,
                "detail": detail,
            },
        )
        if len(self.audit_logs) > 80:
            self.audit_logs = self.audit_logs[:80]

    def _sift_up(self, idx: int):
        while idx > 0:
            parent = (idx - 1) // 2
            if is_higher_priority(self.heap[idx], self.heap[parent]):
                self.heap[idx], self.heap[parent] = self.heap[parent], self.heap[idx]
                idx = parent
            else:
                break

    def _sift_down(self, idx: int):
        n = len(self.heap)
        while True:
            left = 2 * idx + 1
            right = 2 * idx + 2
            best = idx
            if left < n and is_higher_priority(self.heap[left], self.heap[best]):
                best = left
            if right < n and is_higher_priority(self.heap[right], self.heap[best]):
                best = right
            if best != idx:
                self.heap[idx], self.heap[best] = self.heap[best], self.heap[idx]
                idx = best
            else:
                break

    def load(self):
        with self.lock:
            self.heap = []
            if not os.path.exists(DATA_FILE):
                return 0
            seen_codes = set()
            with open(DATA_FILE, "r", encoding="utf-8") as f:
                for line in f:
                    parts = line.strip().split()
                    if len(parts) != 11:
                        continue
                    try:
                        pkg = {
                            "id": parts[0],
                            "recipient": parts[1],
                            "phone": parts[2],
                            "pickup_code": parts[3],
                            "arrival_time": int(parts[4]),
                            "is_urgent": int(parts[5]),
                            "zone": int(parts[6]),
                            "company": int(parts[7]),
                            "area": int(parts[8]),
                            "layer": int(parts[9]),
                            "col": int(parts[10]),
                        }
                    except ValueError:
                        continue
                    if pkg["pickup_code"] in seen_codes or len(self.heap) >= MAX_SIZE:
                        continue
                    seen_codes.add(pkg["pickup_code"])
                    self.heap.append(pkg)
                    self._sift_up(len(self.heap) - 1)
            self._log_unlocked("系统", "加载数据", f"从 data.txt 加载 {len(self.heap)} 条在库记录")
            return len(self.heap)

    def _save_unlocked(self):
        with open(DATA_FILE, "w", encoding="utf-8") as f:
            for p in self.heap:
                f.write(
                    f"{p['id']} {p['recipient']} {p['phone']} {p['pickup_code']} "
                    f"{p['arrival_time']} {p['is_urgent']} {p['zone']} {p['company']} "
                    f"{p['area']} {p['layer']} {p['col']}\n"
                )

    def admin_login(self, staff_id: str, password: str):
        if staff_id == ADMIN_USER and password == ADMIN_PASS:
            token = secrets.token_hex(16)
            with self.lock:
                self.admin_tokens.add(token)
                self._log_unlocked(staff_id, "管理员登录", "成功登录运营调度后台")
            return token
        return None

    def admin_logout(self, token: str):
        with self.lock:
            self.admin_tokens.discard(token)
            self._log_unlocked(ADMIN_USER, "管理员登出", "退出后台管理模式")

    def is_admin(self, token: str) -> bool:
        if not token:
            return False
        with self.lock:
            return token in self.admin_tokens

    def summary(self):
        with self.lock:
            urgent = sum(1 for p in self.heap if p["zone"] == 3)
            large = sum(1 for p in self.heap if p["zone"] == 2)
            small = sum(1 for p in self.heap if p["zone"] == 1)
            phone_buckets = {}
            name_buckets = {}
            for p in self.heap:
                pb = djb2_hash(p["phone"])
                nb = djb2_hash(p["recipient"])
                phone_buckets[pb] = phone_buckets.get(pb, 0) + 1
                name_buckets[nb] = name_buckets.get(nb, 0) + 1
            return {
                "total": len(self.heap),
                "max_size": MAX_SIZE,
                "urgent": urgent,
                "large": large,
                "small": small,
                "top_package": self.heap[0] if self.heap else None,
                "heap_preview": self.heap[:15],
                "audit_logs": self.audit_logs[:30],
                "hash_stats": {
                    "buckets": HASH_BUCKETS,
                    "free_top": MAX_SIZE - len(self.heap),
                    "phone_used_buckets": len(phone_buckets),
                    "phone_max_chain": max(phone_buckets.values()) if phone_buckets else 0,
                    "name_used_buckets": len(name_buckets),
                    "name_max_chain": max(name_buckets.values()) if name_buckets else 0,
                },
            }

    def user_query(self, phone=None, name=None, code=None):
        """普通用户查询：必须提供明确的手机号、姓名或取件码，禁止全库扫描"""
        with self.lock:
            if code:
                hits = [p for p in self.heap if p["pickup_code"].lower() == code.lower()]
                return {"mode": "code", "count": len(hits), "items": [sanitize_for_user(p) for p in hits]}
            if phone:
                hits = [p for p in self.heap if p["phone"] == phone]
                hits.sort(key=lambda x: (1 if x["zone"] == 2 else 0, x["company"], x["area"], x["layer"], x["col"]))
                return {"mode": "phone", "count": len(hits), "items": [sanitize_for_user(p) for p in hits]}
            if name:
                hits = [p for p in self.heap if p["recipient"] == name]
                distinct_phones = {p["phone"] for p in hits}
                if len(distinct_phones) > 1:
                    return {
                        "mode": "name",
                        "need_phone": True,
                        "distinct_count": len(distinct_phones),
                        "count": len(hits),
                        "items": [],
                    }
                hits.sort(key=lambda x: (1 if x["zone"] == 2 else 0, x["company"], x["area"], x["layer"], x["col"]))
                return {"mode": "name", "need_phone": False, "count": len(hits), "items": [sanitize_for_user(p) for p in hits]}
            return {"count": 0, "items": []}

    def admin_list_packages(self, company=None, area=None, zone=None, phone=None, name=None, code=None, overdue_before=None):
        with self.lock:
            res = []
            for p in self.heap:
                if company is not None and p["company"] != company:
                    continue
                if area is not None and p["area"] != area:
                    continue
                if zone is not None and p["zone"] != zone:
                    continue
                if phone and p["phone"] != phone:
                    continue
                if name and p["recipient"] != name:
                    continue
                if code and p["pickup_code"].lower() != code.lower():
                    continue
                if overdue_before is not None and p["arrival_time"] >= overdue_before:
                    continue
                res.append(p)
            if overdue_before is not None:
                res.sort(key=lambda x: x["arrival_time"])
            else:
                res.sort(key=lambda x: (x["company"], x["area"], x["layer"], x["col"]))
            return res

    def _auto_assign_unlocked(self, company: int, zone: int):
        limit = shelf_limit(company)
        occ = {}
        layer_cnt = {}
        existing_codes = {p["pickup_code"] for p in self.heap}
        for p in self.heap:
            if p["company"] == company:
                occ[(p["area"], p["layer"], p["col"])] = True
                layer_cnt[(p["area"], p["layer"])] = layer_cnt.get((p["area"], p["layer"]), 0) + 1

        if zone == 2:
            layers = [5, 6]
            col_limit = MAX_LARGE_COL
        elif zone == 3:
            layers = [2, 3, 1, 4]
            col_limit = MAX_COL
        else:
            layers = [1, 2, 3, 4]
            col_limit = MAX_COL

        for a in range(1, limit + 1):
            for l in layers:
                if layer_cnt.get((a, l), 0) >= col_limit:
                    continue
                for c in range(1, col_limit + 1):
                    if not occ.get((a, l, c)):
                        seq = c
                        while seq <= 99:
                            cand = format_pickup_code(company, a, l, seq)
                            if cand not in existing_codes:
                                return a, l, c, cand
                            seq += 1
        return None

    def add_package(self, payload: dict):
        with self.lock:
            if len(self.heap) >= MAX_SIZE:
                return None, "驿站已满（上限 1000 件），无法入库！"
            recipient = str(payload.get("recipient", "")).strip().replace(" ", "")
            phone = str(payload.get("phone", "")).strip()
            company = int(payload.get("company", 1))
            pkg_type = int(payload.get("pkg_type", 1))
            pkg_id = str(payload.get("id", "")).strip()
            if not recipient or not phone:
                return None, "收件人姓名和手机号不能为空！"
            if company not in (1, 2, 3) or pkg_type not in (1, 2, 3):
                return None, "快递公司或包裹类型参数无效！"

            is_urgent = 1 if pkg_type == 3 else 0
            zone = pkg_type
            arrival_raw = str(payload.get("arrival_time", "")).strip()
            if arrival_raw.isdigit() and len(arrival_raw) == 12:
                arrival_time = int(arrival_raw)
            else:
                arrival_time = int(datetime.now().strftime("%Y%m%d%H%M"))

            if not pkg_id:
                pkg_id = f"XY{datetime.now().strftime('%Y%m%d%H%M%S')[-9:]}"

            slot = self._auto_assign_unlocked(company, zone)
            if slot is None:
                return None, f"【{COMPANY_NAMES[company]}】的【{ZONE_NAMES[zone]}】货架空位已满！"
            area, layer, col, pickup_code = slot

            pkg = {
                "id": pkg_id,
                "recipient": recipient,
                "phone": phone,
                "pickup_code": pickup_code,
                "arrival_time": arrival_time,
                "is_urgent": is_urgent,
                "zone": zone,
                "company": company,
                "area": area,
                "layer": layer,
                "col": col,
            }
            self.heap.append(pkg)
            self._sift_up(len(self.heap) - 1)
            self._save_unlocked()
            self._log_unlocked(
                ADMIN_USER,
                "智能入库",
                f"{pickup_code}（{COMPANY_NAMES[company]}{area}架-{layer}层-{col}列 | {ZONE_NAMES[zone]} | {recipient}）",
            )
            return pkg, None

    def upgrade_to_urgent(self, code: str):
        """管理员特权：将普通包裹升级为加急件，并立即 sift_up 调整二叉堆优先级"""
        with self.lock:
            for i, p in enumerate(self.heap):
                if p["pickup_code"].lower() == code.strip().lower():
                    if p["is_urgent"] == 1:
                        return None, f"{p['pickup_code']} 已经是加急专区包裹了。"
                    p["is_urgent"] = 1
                    p["zone"] = 3
                    self._sift_up(i)
                    self._save_unlocked()
                    self._log_unlocked(ADMIN_USER, "升级加急", f"{p['pickup_code']}（{p['recipient']}）已提升至加急专区并上浮堆序")
                    return p, None
            return None, f"未找到取件码 {code}。"

    def pop_top(self):
        with self.lock:
            if not self.heap:
                return None
            top = self.heap[0]
            last = self.heap.pop()
            if self.heap:
                self.heap[0] = last
                self._sift_down(0)
            self._save_unlocked()
            self._log_unlocked(ADMIN_USER, "优先调度出库", f"Pop 堆顶 {top['pickup_code']}（{top['recipient']}）")
            return top

    def remove_by_code(self, code: str, actor: str = "用户自助"):
        with self.lock:
            idx = -1
            for i, p in enumerate(self.heap):
                if p["pickup_code"].lower() == code.strip().lower():
                    idx = i
                    break
            if idx == -1:
                return None, []
            target = self.heap[idx]
            last = self.heap.pop()
            if idx < len(self.heap):
                self.heap[idx] = last
                if idx > 0 and is_higher_priority(self.heap[idx], self.heap[(idx - 1) // 2]):
                    self._sift_up(idx)
                else:
                    self._sift_down(idx)
            self._save_unlocked()
            self._log_unlocked(actor, "核销出库", f"{target['pickup_code']}（{target['recipient']} | {COMPANY_NAMES[target['company']]}{target['area']}架）")
            remaining = [p for p in self.heap if p["phone"] == target["phone"]]
            remaining.sort(key=lambda x: (1 if x["zone"] == 2 else 0, x["company"], x["area"], x["layer"], x["col"]))
            return target, remaining

    def remove_all_by_phone(self, phone: str):
        with self.lock:
            codes = [p["pickup_code"] for p in self.heap if p["phone"] == phone]
        removed = []
        for c in codes:
            item, _ = self.remove_by_code(c, actor="用户一键全取")
            if item:
                removed.append(item)
        return removed


ENGINE = StationEngine()


class StationHandler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=WEB_DIR, **kwargs)

    def log_message(self, format, *args):
        pass

    def _get_token(self) -> str:
        return self.headers.get("X-Admin-Token", "").strip()

    def _require_admin(self) -> bool:
        if not ENGINE.is_admin(self._get_token()):
            self._send_json({"ok": False, "error": "需要管理员登录后才能访问该接口！"}, 401)
            return False
        return True

    def _send_json(self, data, status=200):
        body = json.dumps(data, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _read_json(self):
        length = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(length) if length > 0 else b"{}"
        return json.loads(raw.decode("utf-8"))

    def do_GET(self):
        parsed = urlparse(self.path)
        # ---------- 普通用户公开接口（严格限制：仅查询本人或指定取件码） ----------
        if parsed.path == "/api/user/query":
            qs = parse_qs(parsed.query)
            phone = qs["phone"][0].strip() if "phone" in qs else None
            name = qs["name"][0].strip() if "name" in qs else None
            code = qs["code"][0].strip() if "code" in qs else None
            self._send_json(ENGINE.user_query(phone=phone, name=name, code=code))
            return

        # ---------- 管理员受保护接口（必须携带有效管理员 Token） ----------
        if parsed.path == "/api/admin/summary":
            if not self._require_admin():
                return
            self._send_json(ENGINE.summary())
            return

        if parsed.path == "/api/admin/packages":
            if not self._require_admin():
                return
            qs = parse_qs(parsed.query)
            company = int(qs["company"][0]) if "company" in qs and qs["company"][0] else None
            area = int(qs["area"][0]) if "area" in qs and qs["area"][0] else None
            zone = int(qs["zone"][0]) if "zone" in qs and qs["zone"][0] else None
            phone = qs["phone"][0].strip() if "phone" in qs else None
            name = qs["name"][0].strip() if "name" in qs else None
            code = qs["code"][0].strip() if "code" in qs else None
            overdue = int(qs["overdue_before"][0]) if "overdue_before" in qs and qs["overdue_before"][0] else None
            items = ENGINE.admin_list_packages(company, area, zone, phone, name, code, overdue)
            self._send_json({"count": len(items), "items": items})
            return

        if parsed.path == "/":
            self.path = "/index.html"
        super().do_GET()

    def do_POST(self):
        parsed = urlparse(self.path)

        # ---------- 管理员登录 / 登出 ----------
        if parsed.path == "/api/admin/login":
            payload = self._read_json()
            token = ENGINE.admin_login(
                str(payload.get("staff_id", "")).strip(),
                str(payload.get("password", "")).strip(),
            )
            if not token:
                self._send_json({"ok": False, "error": "工号或密码错误（演示账号 M1001 / admin2026）"}, 401)
            else:
                self._send_json({"ok": True, "token": token, "staff_id": ADMIN_USER})
            return

        if parsed.path == "/api/admin/logout":
            ENGINE.admin_logout(self._get_token())
            self._send_json({"ok": True})
            return

        # ---------- 普通用户自助取件接口 ----------
        if parsed.path == "/api/user/pickup":
            payload = self._read_json()
            code = str(payload.get("code", "")).strip()
            pkg, remaining = ENGINE.remove_by_code(code, actor="用户自助取件")
            if not pkg:
                self._send_json({"ok": False, "error": f"未找到取件码 {code} 对应的待取快递。"}, 404)
            else:
                self._send_json({
                    "ok": True,
                    "package": sanitize_for_user(pkg),
                    "remaining": [sanitize_for_user(x) for x in remaining],
                })
            return

        if parsed.path == "/api/user/pickup_all":
            payload = self._read_json()
            phone = str(payload.get("phone", "")).strip()
            if not phone:
                self._send_json({"ok": False, "error": "请提供本人手机号。"}, 400)
                return
            removed = ENGINE.remove_all_by_phone(phone)
            self._send_json({
                "ok": True,
                "count": len(removed),
                "removed": [sanitize_for_user(x) for x in removed],
            })
            return

        # ---------- 管理员受保护写操作接口 ----------
        if parsed.path == "/api/admin/add":
            if not self._require_admin():
                return
            pkg, err = ENGINE.add_package(self._read_json())
            if err:
                self._send_json({"ok": False, "error": err}, 400)
            else:
                self._send_json({"ok": True, "package": pkg, "summary": ENGINE.summary()})
            return

        if parsed.path == "/api/admin/pop":
            if not self._require_admin():
                return
            pkg = ENGINE.pop_top()
            if not pkg:
                self._send_json({"ok": False, "error": "当前队列为空，无待调度快递！"}, 400)
            else:
                self._send_json({"ok": True, "package": pkg, "summary": ENGINE.summary()})
            return

        if parsed.path == "/api/admin/remove":
            if not self._require_admin():
                return
            code = str(self._read_json().get("code", "")).strip()
            pkg, _ = ENGINE.remove_by_code(code, actor=ADMIN_USER)
            if not pkg:
                self._send_json({"ok": False, "error": f"未找到取件码 {code}。"}, 404)
            else:
                self._send_json({"ok": True, "package": pkg, "summary": ENGINE.summary()})
            return

        if parsed.path == "/api/admin/upgrade_urgent":
            if not self._require_admin():
                return
            code = str(self._read_json().get("code", "")).strip()
            pkg, err = ENGINE.upgrade_to_urgent(code)
            if err:
                self._send_json({"ok": False, "error": err}, 400)
            else:
                self._send_json({"ok": True, "package": pkg, "summary": ENGINE.summary()})
            return

        if parsed.path == "/api/admin/reload":
            if not self._require_admin():
                return
            cnt = ENGINE.load()
            self._send_json({"ok": True, "loaded": cnt, "summary": ENGINE.summary()})
            return

        if parsed.path == "/api/admin/reset_demo":
            if not self._require_admin():
                return
            gen_script = os.path.join(BASE_DIR, "gen_data.py")
            if os.path.exists(gen_script):
                subprocess.run([sys.executable, gen_script], cwd=BASE_DIR, check=True)
            cnt = ENGINE.load()
            self._send_json({"ok": True, "loaded": cnt, "summary": ENGINE.summary()})
            return

        self._send_json({"ok": False, "error": "Unknown endpoint"}, 404)


def main():
    preferred_port = int(sys.argv[1]) if len(sys.argv) > 1 and sys.argv[1].isdigit() else 8080
    no_browser = "--no-browser" in sys.argv
    server = None
    port = preferred_port
    for candidate in (preferred_port, 8081, 8888, 18080, 0):
        try:
            server = ThreadingHTTPServer(("127.0.0.1", candidate), StationHandler)
            port = server.server_address[1]
            break
        except OSError:
            continue
    if server is None:
        print("[错误] 无法绑定本地端口，请检查系统防火墙设置。")
        sys.exit(1)

    url = f"http://localhost:{port}"
    print("======================================================")
    print("  西邮快递驿站智能调度系统 · 角色隔离可视化平台")
    print(f"  访问地址: {url}")
    print(f"  管理员演示账号: {ADMIN_USER} / {ADMIN_PASS}")
    print(f"  数据文件: {DATA_FILE} (已加载 {len(ENGINE.heap)} 条记录)")
    print("  按 Ctrl+C 或关闭本窗口可停止服务")
    print("======================================================")
    if not no_browser:
        threading.Timer(0.6, lambda: webbrowser.open(url)).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n服务已停止。")
        server.server_close()


if __name__ == "__main__":
    main()
