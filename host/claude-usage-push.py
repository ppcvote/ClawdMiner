# Pushes Claude usage JSON to the ESP32-S3 desk display every 60s.
# Outbound-only: no inbound firewall rule needed on this PC.
import json
import subprocess
import time
import urllib.request
from datetime import datetime, timezone

try:
    import psutil
except ImportError:
    psutil = None

TARGETS = ["192.168.0.9", "clawd.local"]  # last known IP first, mDNS fallback
PORT = 8788

MODEL_SHORT = {
    "claude-fable-5": "F5",
    "claude-opus-4-8": "O4.8",
    "claude-sonnet-5": "S5",
    "claude-haiku-4-5": "H4.5",
}


def short_model(m):
    for k, v in MODEL_SHORT.items():
        if m.startswith(k):
            return v
    return m.split("-")[1][:4] if "-" in m else m[:4]


def run_ccusage(args):
    out = subprocess.run(
        "ccusage " + args, shell=True, capture_output=True, text=True, timeout=120
    )
    return json.loads(out.stdout)


def gather():
    d = {"active": False}
    try:
        blocks = run_ccusage("blocks --json --active").get("blocks", [])
        if blocks and blocks[0].get("isActive"):
            b = blocks[0]
            end = datetime.fromisoformat(b["endTime"].replace("Z", "+00:00"))
            rem = max(0, int((end - datetime.now(timezone.utc)).total_seconds() // 60))
            d = {
                "active": True,
                "cost": round(b.get("costUSD", 0), 2),
                "burn": round((b.get("burnRate") or {}).get("costPerHour", 0), 1),
                "tok": b.get("totalTokens", 0),
                "rem": rem,
                "models": " ".join(short_model(m) for m in b.get("models", [])[:3]),
            }
        try:
            today = datetime.now().strftime("%Y%m%d")
            daily = run_ccusage(f"daily --json --since {today}").get("daily", [])
            if daily:
                d["today"] = round(daily[-1].get("totalCost", 0), 2)
        except Exception:
            pass
    except Exception as e:
        d = {"active": False, "err": str(e)[:80]}
    d["ts"] = int(time.time())
    return d


# evolution ladder (lifetime tokens). Tuned so a power user reaches GOLDEN ~stage 5.
STAGES = [
    (0, "EGG"),
    (10_000_000, "BABY"),
    (200_000_000, "CRAB"),
    (2_000_000_000, "ARMORED"),
    (10_000_000_000, "GOLDEN"),
    (30_000_000_000, "CYBER"),
]

_game_cache = {"life_tok": 0, "life_cost": 0.0}

def gather_game():
    # ccusage IS the persistent ledger: sum all days = lifetime totals
    try:
        daily = run_ccusage("daily --json").get("daily", [])
        life_tok = sum(x.get("totalTokens", 0) for x in daily)
        life_cost = sum(x.get("totalCost", 0) for x in daily)
        _game_cache["life_tok"] = life_tok
        _game_cache["life_cost"] = life_cost
    except Exception:
        life_tok = _game_cache["life_tok"]
        life_cost = _game_cache["life_cost"]
    stage = 0
    for i, (thr, _name) in enumerate(STAGES):
        if life_tok >= thr:
            stage = i
    cur_thr = STAGES[stage][0]
    nxt_thr = STAGES[stage + 1][0] if stage + 1 < len(STAGES) else None
    prog = 1.0 if nxt_thr is None else max(0.0, min(1.0, (life_tok - cur_thr) / (nxt_thr - cur_thr)))
    lvl = int((life_tok / 1_000_000) ** 0.5)

    # this week's total tokens + this week's Fable 5 tokens (per-model breakdown)
    wtok = 0
    ftok = 0
    try:
        wk = run_ccusage("weekly --json").get("weekly", [])
        if wk:
            latest = wk[-1]
            wtok = latest.get("totalTokens", 0)
            for mb in latest.get("modelBreakdowns", []):
                if mb.get("modelName") == "claude-fable-5":
                    ftok += (mb.get("cacheCreationTokens", 0) + mb.get("cacheReadTokens", 0)
                             + mb.get("inputTokens", 0) + mb.get("outputTokens", 0))
    except Exception:
        pass

    return {
        "g_stage": stage,
        "g_name": STAGES[stage][1],
        "g_lvl": lvl,
        "g_coins": int(life_cost),
        "g_prog": round(prog, 3),
        "g_ltok": life_tok,
        "g_nxt": nxt_thr or 0,
        "wtok": wtok,
        "ftok": ftok,
    }


def gather_sys():
    s = {}
    if psutil:
        try:
            s["cpu"] = round(psutil.cpu_percent(interval=0.6))
            s["ram"] = round(psutil.virtual_memory().percent)
        except Exception:
            pass
    try:
        out = subprocess.run(
            "nvidia-smi --query-gpu=utilization.gpu,memory.used,memory.total,temperature.gpu "
            "--format=csv,noheader,nounits",
            shell=True, capture_output=True, text=True, timeout=8,
        ).stdout.strip().splitlines()[0]
        g_util, g_used, g_total, g_temp = [int(x) for x in out.split(",")]
        s["gpu"] = g_util
        s["gtemp"] = g_temp
        s["vram"] = round(100 * g_used / g_total)
    except Exception:
        pass
    return s


def push(d):
    body = json.dumps(d).encode()
    for host in list(TARGETS):
        try:
            req = urllib.request.Request(
                f"http://{host}:{PORT}/", data=body,
                headers={"Content-Type": "application/json"}, method="POST",
            )
            with urllib.request.urlopen(req, timeout=6) as r:
                if r.status == 200:
                    # remember the winner for next round
                    if TARGETS[0] != host:
                        TARGETS.remove(host)
                        TARGETS.insert(0, host)
                    return True
        except Exception:
            continue
    return False


SYS_EVERY = 4           # refresh ccusage blocks every 4 ticks (60s)
GAME_EVERY = 20         # refresh lifetime ledger every 20 ticks (5 min, heavier)
last_usage = {"active": False}
last_game = {}
usage_age = 999
game_age = 999

while True:
    try:
        if usage_age >= SYS_EVERY:
            last_usage = gather()
            usage_age = 0
        if game_age >= GAME_EVERY:
            last_game = gather_game()
            game_age = 0
        payload = dict(last_usage)
        payload.update(last_game)
        payload.update(gather_sys())
        payload["ts"] = int(time.time())
        push(payload)
        usage_age += 1
        game_age += 1
    except Exception:
        pass
    time.sleep(15)
