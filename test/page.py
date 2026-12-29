import os, sqlite3, subprocess, tempfile
from pathlib import Path
H = Path(__file__).resolve().parent; T = Path(tempfile.mkdtemp()); U = "1abc2def"
f = T / f"system_data/savedata_prospero/{U}/db/user/savedata.db"; f.parent.mkdir(parents=True); (T/"data").mkdir(); (T/f"user/home/{U}").mkdir(parents=True); (T/f"user/home/{U}/username.dat").write_bytes(b"Player One")
d = sqlite3.connect(f); d.execute("CREATE TABLE savedata (title_id,dir_name,main_title,sub_title,detail,user_param,mtime)")
for i, (n, p) in enumerate((("The End of the Road", 0x1fc8100), ("VIModLoader", 0), ("Building a Life", 0x1c548100))):
    d.execute("INSERT INTO savedata VALUES ('PPSA38500',?,'GTA',?,'',?,'2026-12-28T19:02:00.00Z')", (f"SAVEDATASARC{i:04}", n, p))
d.commit()
s = subprocess.Popen([H.parent / "build/test-server"], env={**os.environ, "TEST_ROOT": str(T)}, stdout=subprocess.PIPE, text=True); s.stdout.readline(); s.stdout.readline()
js = r'''
const { chromium } = require("playwright"); const fs = require("fs");
(async () => {
  const b = await chromium.launch(); const p = await b.newPage({ viewport: { width: 390, height: 844 }, deviceScaleFactor: 2 }); const bad = [];
  p.on("pageerror", e => bad.push(String(e))); p.on("dialog", d => bad.push("dialog"));
  const ok = (w, c) => { console.log(c ? "ok  " : "FAIL", w); if (!c) process.exitCode = 1; };
  await p.goto("http://127.0.0.1:8097/"); await p.waitForSelector("li");
  const row = n => p.locator("li").nth(n);
  ok("three saves", await p.locator("li").count() === 3); ok("100%", (await row(0).innerText()).includes("The End of the Road (100%)"));
  await row(0).locator("input").fill("Leonida x Malice x Replay"); await row(0).locator("input").press("Enter");
  await p.waitForFunction(() => document.querySelector(".shown").textContent === "Leonida x Malice x Replay");
  ok("renamed", (await row(0).innerText()).includes("Renamed.")); ok("way back", await row(0).getByRole("button", { name: /Use the game/ }).count() === 1);
  await row(2).locator("input").fill("<img src=x onerror=alert(1)>"); await row(2).getByRole("button", { name: "Rename" }).click();
  await p.waitForFunction(() => document.querySelectorAll(".shown")[2].textContent.startsWith("<img")); ok("a name is only text", await p.locator("li img").count() === 0);
  await row(2).getByRole("button", { name: /Use the game/ }).click(); await p.waitForFunction(() => document.querySelectorAll(".shown")[2].textContent.startsWith("Building a Life")); ok("reset", true);
  await row(1).locator("input").fill("half typed"); await p.waitForTimeout(5500); ok("typing survives the refresh", await row(1).locator("input").inputValue() === "half typed"); await row(1).locator("input").fill("");
  await p.screenshot({ path: process.argv[2] + "/page.png", fullPage: true });
  fs.writeFileSync(process.argv[3] + "/running", "PPSA38500"); await p.waitForFunction(() => document.querySelector("#notice").textContent.includes("GTA VI is open"), null, { timeout: 8000 });
  ok("game open: buttons off", await row(0).getByRole("button", { name: "Rename" }).isDisabled()); fs.unlinkSync(process.argv[3] + "/running");
  await p.setViewportSize({ width: 320, height: 640 }); ok("no sideways scrolling", await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  await p.getByRole("button", { name: /^Stop/ }).click(); await p.waitForFunction(() => document.querySelector("#notice").textContent.includes("has stopped")); ok("stop", true);
  ok("no script errors " + bad, !bad.length); await b.close();
})();'''
(T / "t.js").write_text(js)
r = subprocess.run(["node", T / "t.js", H, T], env={**os.environ, "NODE_PATH": "/opt/node-tools/node_modules", "PLAYWRIGHT_BROWSERS_PATH": "/opt/pw-browsers", "NO_PROXY": "127.0.0.1"}, timeout=60); s.wait(5); raise SystemExit(r.returncode)
