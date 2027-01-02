# LP1 Colonies — Local Split-Screen Campaign Co-op

**Lost Planet: Extreme Condition – Colonies Edition** (Steam app 45720, DirectX 9 executable)

Two-player **local split-screen co-op for the single-player campaign** on one PC, with two controllers. Works by default on **one 1920×1080 monitor** (split into two halves), with an optional **two-monitor mode** (each player gets a full 1920×1080 screen).

> ⚠️ **مهم / Important**
> - هذا مود **تجريبي** مبني بمساعدة الذكاء الاصطناعي، وقد يحتوي على أخطاء أو crashes أو مشاكل حفظ/عرض. استخدمه على مسؤوليتك، وخذ نسخة احتياطية من مجلد اللعبة والحفظات قبل الاستخدام.
> - This is an **experimental AI-assisted mod** that may contain bugs, crashes, display glitches or save-related issues. Back up your game folder and saves first.
> - **DX9 فقط**: شغّل `LostPlanetColoniesDX9.exe`. نسخة DX10 غير مدعومة.

---

## العربية

### المميزات
- **تعاون محلي (سبلت سكرين) للحملة**: اللاعب الأول (P1) واللاعب الثاني (P2) داخل نفس المهمة، كل واحد بيد تحكم (P1 = يد 0، P2 = يد 1).
- **الوضع الافتراضي: شاشة واحدة** 1920×1080 مقسومة نصفين (P1 يسار، P2 يمين).
- **وضع الشاشتين (اختياري)**: شاشتان 1920×1080 جانب بعض (سطح مكتب 3840×1080) — كل لاعب على شاشته بكامل 1920×1080 بدون تمطيط. الشرح بالأسفل.
- **القوائم والفيديوهات والعروض**: تظهر 16:9 طبيعية على الشاشة الأساسية وتُنسخ على الثانية (في وضع الشاشتين).
- **قائمة F8** (تظهر على الشاشتين وتُحفظ في `lp1coop.ini`):
  - الصفحة الرئيسية: سرعة اللاعب/الـ VS، طول الخطاف، FOV، مؤقت إخفاء الهود، قوة الطلقات، **Screen Layout (شاشة/شاشتين)**، Swap Screens، **Split Orientation (يمين/يسار أو فوق/تحت)**، ذخيرة لا نهائية، T-ENG لا نهائي، حصانة P2، صداقة النيران، P1 Infinite HP، P1 Unaffected، سحب P2 بعد العروض، LB Pull Partner.
  - صفحة **LIGHTING / DISPLAY** (Tab أو F9): Brightness، Gamma، Highlight Limit، White Balance، HDR (Low/Medium/High)، Windows HDR (تشغيل/إطفاء HDR حق ويندوز).
- **LB Pull Partner**: LB عند P1 يسحب P2 لمكانه، وLB عند P2 يسحب P1 لمكانه.
- **ثبات تجهيز P2**: P2 يحتفظ بأسلحته وذخيرته بعد التشيكبوينت/انتقال المرحلة (مجرب حياً).
- **زر View/Select (وضع الشاشتين)**: ينسخ تجهيز أسلحة P1 الحالي (النوع + الذخيرة) إلى P2، والزر محجوز للمود فما يفتح الـPDA (وكراش الـPDA القديم انحل).
- **Windows HDR**: من F8 ← LIGHTING / DISPLAY ← Windows HDR تشغّل/تطفي HDR حق ويندوز لكل الشاشات المدعومة من داخل اللعبة، والمود يراقب تغيير HDR ويعيد تطبيق/إرجاع gamma الرامب عشان الإضاءة ما تخرب.
- **Infinite Ammo** يشمل بعد مدفع الـCannon الداخلي للآلي الجديد (uVs53) — يرجع يتعبى 30.
- **ثبات**: إعادة بناء/ربط الـHUD للاعبين بعد أي STAGE RESET، ومنع سحب LB وقت الكت سين/الموت/انتقال المرحلة.
- سحب P2 تلقائياً بعد العروض، منع الضرر الودّي (اختياري)، إصلاحات كاميرا/هود P2.
- **وضع فوق/تحت** (`SplitHorizontal=1` أو من F8 ← Split Orientation): P2 تحت P1. كل نافذة 1920×540، فالهود يتصغّر تلقائياً إلى 75% بنِسب صحيحة (بدون تمطيط)، ومجموعة الرادار تصغر إلى 55% في الزاوية أعلى-يمين، والأداء ~60 إطار (هوك الهود محسّن).
- **سحب P2 تلقائياً بعد STAGE RESET / Mission Select**: P2 يُسحب جنب P1 بعد تحميل المرحلة أو تغيير المهمة أو إعادة تبنّي P2، فما يظل في موقع المهمة القديمة.
- **أي يد تأكّد**: في شاشات الشرح/التنبيه/الإيقاف/النتائج والعروض، زر A/التأكيد من يد اللاعب الأول أو الثاني يشتغل (دمج إدخال اليدين).
- **الآلي (Vital Suit) مع P2**: حفظ تجهيز P2 يشتغل فقط على قدميه وما يستبدل أسلحة الآلي، فـ P2 داخل الآلي يستخدم مدافعه وصواريخه؛ وركوب/نزول P1 للآلي ما يعتبر تغيير مرحلة وما يسحب P2.
- **الإعدادات الافتراضية قريبة من اللعبة الأصلية** (سرعة 1.0، طول الخطاف 1200، FOV 50، الهود ثابت، ذخيرة/طاقة/دم طبيعي).

### المتطلبات
- Windows 10/11 + **Lost Planet: Extreme Condition – Colonies Edition** من Steam.
- تشغيل **`LostPlanetColoniesDX9.exe`** (نسخة DX9).
- يدتان XInput (P1 = pad 0، P2 = pad 1).
- **شاشة واحدة 1920×1080** للوضع الافتراضي، أو **شاشتان 1920×1080** جانبيّة لوضع الشاشتين.
- نسخة احتياطية من مجلد الحفظ `%LOCALAPPDATA%\CAPCOM\lostplanetcolonies`.

### التثبيت والتشغيل الأول
1. حمّل أحدث إصدار من [Releases](../../releases) (`dinput8.dll` + `lp1coop.ini`).
2. انسخ `dinput8.dll` و`lp1coop.ini` بجانب `LostPlanetColoniesDX9.exe` (خذ نسخة احتياطية من أي `dinput8.dll` قديم).
3. تأكد أن `lp1coop.ini` يحتوي:
   ```ini
   [net]
   Split=1
   ```
   والإعدادات الافتراضية فيها `Screens=1` (شاشة واحدة).
4. شغّل `LostPlanetColoniesDX9.exe`.
5. اضغط **F8** لفتح قائمة الخيارات (Tab/F9 لصفحة الإضاءة).

> اللعبة تحمّل `dinput8.dll` من مجلدها تلقائياً عند التشغيل (نفس أسلوب ASI/proxy). أي نسخة `dinput8.dll` أصلية في المجلد يتم استبدالها — احتفظ بنسخة احتياطية.

### طريقة تشغيل وضع الشاشتين
وضع الشاشتين اختياري، والافتراضي شاشة واحدة.

**المتطلبات:**
- شاشتان بدقة 1920×1080 لكل واحدة، مرتبتان **جانب بعض** في ويندوز (Extended display، سطح المكتب الوهمي 3840×1080). الشاشتان يجب أن تكونا بنفس الارتفاع/المحاذاة العلوية.
- تشغيل اللعبة من `LostPlanetColoniesDX9.exe` (DX9).

**التفعيل:**
1. افتح `lp1coop.ini` بجانب اللعبة وعدّل تحت `[options]`:
   ```ini
   Screens=2
   ```
   (أو من داخل اللعبة: F8 → `Screen Layout` → `2 screens`، لكن **أعد تشغيل اللعبة** بعد التغيير لأن حجم النافذة/الـ backbuffer يُحدد عند الإقلاع.)
2. شغّل `LostPlanetColoniesDX9.exe`:
   - **أثناء اللعب**: نافذة واحدة borderless بحجم 3840×1080 موزعة على الشاشتين؛ P1 على اليسار وP2 على اليمين، كل واحد بكاميرا وهود مستقلين في منتصف شاشته 1920×1080 وبدون تمطيط.
   - **القوائم/الإيقاف/الفيديوهات/العروض**: تُعرض 1920×1080 بنسبة 16:9 طبيعية على الشاشة الأولى وتُنسخ تلقائياً على الشاشة الثانية (DWM mirror) بدون ضغط.
3. لو تبي تعكس الشاشتين (P1 يمين / P2 يسار): `SwapScreens=1` تحت `[options]` (أو من F8) وأعد التشغيل.
4. لإرجاع الوضع الافتراضي (شاشة واحدة): `Screens=1` وأعد التشغيل.

**ملاحظات وضع الشاشتين:**
- إذا كانت الشاشتان بترتيب مختلف في ويندوز، رتّبهما من إعدادات العرض (Display settings) بحيث تكون الشاشة الأساسية يسار والثانية يمين.
- في وضع الشاشتين لا تستخدم Fullscreen داخل اللعبة؛ المود يدير النافذة borderless بنفسه.
- أوقف أي برنامج تحجيم/DPI scaling على الشاشتين إن ظهرت مشاكل أبعاد.

### قائمة F8 (`lp1coop.ini` → `[options]`)

> الافتراضيات مضبوطة قريبة من إعدادات اللعبة الأصلية (سرعة 1.0، طول الخطاف 1200، FOV 50، الهود لا يختفي، ذخيرة/طاقة/دم طبيعي).

| الخيار | مفتاح INI | الافتراضي | المدى |
|---|---|---|---|
| Player Speed (x) | `PlayerSpeed` | 1.0 | 0.5 – 4.0 |
| VS Speed (x) | `VSSpeed` | 1.0 | 0.5 – 4.0 |
| Anchor Length | `AnchorLength` | 1200 | 1200 – 8000 |
| FOV (deg) | `Fov` | 50 | 50 – 120 |
| HUD Hide (sec) | `HudHideSec` | 0.0 | 0 – 10 (0 = لا يختفي) |
| Air Pull Speed | `AirPullSpeed` | 30 | 20 – 150 |
| Shot Power (x) | `ShotPower` | 1.0 | 1.0 – 10.0 |
| Screen Layout | `Screens` | 1 (شاشة واحدة) | 1 أو 2 (شاشتان) |
| Swap Screens | `SwapScreens` | 0 | 0 أو 1 |
| Split Orientation | `SplitHorizontal` | 0 (يمين/يسار) | 0 = يمين/يسار، 1 = فوق/تحت |
| Infinite Ammo | `InfiniteAmmo` | 0 | 0 أو 1 |
| Infinite T-ENG | `InfiniteTeng` | 0 | 0 أو 1 |
| P2 Invulnerable | `P2Invuln` | 0 | 0 أو 1 |
| Friendly Fire | `FriendlyFire` | 0 | 0 أو 1 |
| P1 Infinite HP | `P1InfiniteHP` | 0 | 0 أو 1 |
| P1 Unaffected | `P1Unaffected` | 0 | 0 أو 1 |
| Pull P2 After Cutscene | `PullP2Cutscene` | 1 | 0 أو 1 |
| LB Pull Partner (P1/P2) | `LbPullP2` | 1 | 0 أو 1 |
| Brightness (%) | `Brightness` | 100 | 30 – 150 |
| Gamma | `Gamma` | 1.00 | 0.60 – 3.00 |
| Highlight Limit (%) | `Highlight` | 100 | 40 – 100 |
| White Balance (K) | `WhiteBalance` | 6500 | 3500 – 9500 |
| HDR | `Hdr` | 0 (Low) | 0=Low، 1=Medium، 2=High |

- `Split=1` تحت `[net]` يشغّل وضع اللعب المحلي (سبلت سكرين) ويعطّل الشبكة.
- اللوج: `lp1coop.log` بجانب اللعبة، وأحياناً `lp1crash_<pid>.dmp` و`lp1ring_<pid>.log`.

### البناء من المصدر
يتطلب Visual Studio 2022 Build Tools (x86 `cl.exe`):
```bat
cd src
build.bat
```
الناتج `src\dinput8.dll`. يستخدم [MinHook](https://github.com/TsudaKageyu/minhook) المرفق في `third_party/minhook` (رخصة BSD-2-Clause).

### مشاكل معروفة
- **رادار P2**: الدائرة والمؤشر يظهران لكن بلا نقاط/أهداف أحياناً.
- **T-ENG عند P2**: لا ينقص أحياناً (P1 طبيعي).
- **HDR**: خيار HDR يعمل عبر إعدادات اللعبة؛ قد يحتاج إعادة تشغيل.
- نسخة DX10 غير مدعومة.
- المود تجريبي وقد تحدث مشاكل حفظ/استقرار؛ احتفظ بنسخ احتياطية.

### الدعم
راجع [SUPPORT.md](SUPPORT.md) أو صفحة الدعم: https://anoos1987.github.io/lp1-colonies-coop/
- دعم اختياري عبر Ko-fi: https://ko-fi.com/anoos1987
- البلاغات والأفكار: [Issues](../../issues)

---

## English

### Features
- **Local 2-player split-screen campaign co-op** in one game process (DX9 build): both players in the same campaign mission, each with their own controller (P1 = pad 0, P2 = pad 1).
- **Default: single monitor** 1920×1080 split into two halves (P1 left, P2 right).
- **Optional two-monitor mode**: two 1920×1080 monitors side by side (3840×1080 virtual desktop), each player gets a full 1920×1080 screen with no stretching. See below.
- **Menus, videos & cutscenes**: rendered 16:9 at 1920×1080 on the primary monitor and mirrored to the second monitor (two-monitor mode).
- **F8 options overlay** (saved to `lp1coop.ini`):
  - Main page: player/VS speed, anchor length, FOV, HUD auto-hide delay, shot power, **Screen Layout (1/2 screens)**, Swap Screens, **Split Orientation (Left/Right or Top/Bottom)**, infinite ammo, infinite T-ENG, P2 invulnerability, friendly fire, P1 Infinite HP, P1 Unaffected, Pull P2 After Cutscene, LB Pull Partner.
  - **LIGHTING / DISPLAY** page (Tab/F9): Brightness, Gamma, Highlight Limit, White Balance, HDR (Low/Medium/High), Windows HDR (On/Off toggle for Windows HDR).
- **LB Pull Partner**: LB on P1 pulls P2 to P1; LB on P2 pulls P1 to P2.
- **P2 loadout persistence**: P2 keeps his weapon loadout and ammo across checkpoints/stage resets (live-verified).
- **View/Select button (split mode)**: copies P1's current weapon loadout (weapon types + ammo) to P2; the button is consumed by the mod, so it no longer opens the PDA (and the old PDA crash is fixed).
- **Windows HDR**: F8 -> LIGHTING/DISPLAY -> Windows HDR toggles Windows HDR (Advanced Color) on all active HDR-capable monitors from inside the game. The mod also watches Windows HDR changes and restores/re-applies the gamma ramp so the game lighting is not left wrong.
- **Infinite Ammo** also covers the new Vital Suit (uVs53) internal Cannon (refilled to 30).
- **Stability**: HUD objects for both players are rebuilt/re-registered after stage resets; LB pull is ignored during cutscenes/death/stage transitions.
- Automatic P2 pull after cutscenes, optional friendly-fire blocking, P2 camera/HUD fixes.
- **Top/Bottom split orientation** (`SplitHorizontal=1` or F8 → Split Orientation): P2 below P1. Each viewport is 1920×540, so the HUD is automatically scaled to 75% with correct proportions (no horizontal stretch), the radar cluster is scaled to 55% in the top-right corner, and the game runs at ~60 fps (optimized HUD hook).
- **Automatic P2 pull after stage reset / Mission Select**: P2 is pulled next to P1 after a stage load, Mission Select change, or P2 re-adopt so he never stays behind at the old mission position.
- **Either controller confirms**: hint/help pages, pause, result screens and cutscenes accept A/confirm from either P1 or P2 gamepad (both pads' raw button entries are merged).
- **Vital Suit with P2**: P2 loadout persistence only touches the on-foot human character, never a VS actor's weapon slots, so P2 inside a VS uses the mech's own weapons; P1 mounting/dismounting a VS is no longer treated as a stage reset and does not pull P2.
- **Defaults are kept close to the original game** (speed 1.0, anchor 1200, FOV 50, HUD always visible, normal ammo/T-ENG/health).

### Requirements
- Windows 10/11 + **Lost Planet: Extreme Condition – Colonies Edition** (Steam app 45720).
- Launch **`LostPlanetColoniesDX9.exe`** (DX9 build; the DX10 build is not supported).
- Two XInput controllers (P1 = pad 0, P2 = pad 1).
- **One 1920×1080 monitor** for the default single-screen mode, or **two 1920×1080 monitors side by side** for two-monitor mode.
- Back up your save folder `%LOCALAPPDATA%\CAPCOM\lostplanetcolonies` first.

### Install & first run
1. Download the latest [Release](../../releases) (`dinput8.dll` + `lp1coop.ini`).
2. Copy both next to `LostPlanetColoniesDX9.exe` (back up any existing `dinput8.dll` first).
3. Make sure `lp1coop.ini` has:
   ```ini
   [net]
   Split=1
   ```
   The bundled defaults use `Screens=1` (single monitor).
4. Launch `LostPlanetColoniesDX9.exe`.
5. Press **F8** to open the options menu (Tab/F9 for the lighting page).

> The game loads `dinput8.dll` from its folder automatically on launch (proxy/ASI style). Keep a backup of the original `dinput8.dll`.

### How to use two-monitor mode
Two-monitor mode is optional; single screen is the default.

**Requirements:**
- Two monitors, each 1920×1080, arranged **side by side** in Windows Display Settings (Extended desktop, 3840×1080 virtual desktop, aligned top edges).
- Launch via `LostPlanetColoniesDX9.exe` (DX9).

**Enable:**
1. Edit `lp1coop.ini` next to the game and set under `[options]`:
   ```ini
   Screens=2
   ```
   (Or in-game: F8 → `Screen Layout` → `2 screens`, then **restart the game** — the window/backbuffer size is chosen at launch.)
2. Launch `LostPlanetColoniesDX9.exe`:
   - **Gameplay**: one borderless 3840×1080 window spanning both monitors; P1 on the left, P2 on the right, each with an independent camera and HUD centered on their own 1920×1080 screen with no stretching.
   - **Menus / pause / videos / cutscenes**: 1920×1080 16:9 content on monitor 1, mirrored to monitor 2 via DWM, without squashing.
3. To swap sides (P1 right / P2 left): set `SwapScreens=1` under `[options]` (or F8) and restart.
4. To return to single-screen: set `Screens=1` and restart.

**Notes:**
- If Windows orders your monitors differently, rearrange them in Display Settings so the primary monitor is on the left.
- Don't use in-game Fullscreen in two-monitor mode; the mod manages the borderless window itself.
- Disable per-monitor DPI scaling if you see sizing issues.

### F8 options (`lp1coop.ini` → `[options]`)

> Defaults are kept close to the original game values.

| Option | INI key | Default | Range |
|---|---|---|---|
| Player Speed (x) | `PlayerSpeed` | 1.0 | 0.5 – 4.0 |
| VS Speed (x) | `VSSpeed` | 1.0 | 0.5 – 4.0 |
| Anchor Length | `AnchorLength` | 1200 | 1200 – 8000 |
| FOV (deg) | `Fov` | 50 | 50 – 120 |
| HUD Hide (sec) | `HudHideSec` | 0.0 | 0 – 10 (0 = never hide) |
| Air Pull Speed | `AirPullSpeed` | 30 | 20 – 150 |
| Shot Power (x) | `ShotPower` | 1.0 | 1.0 – 10.0 |
| Screen Layout | `Screens` | 1 (single monitor) | 1 or 2 (two monitors) |
| Swap Screens | `SwapScreens` | 0 | 0 or 1 |
| Split Orientation | `SplitHorizontal` | 0 (Left/Right) | 0 = Left/Right, 1 = Top/Bottom |
| Infinite Ammo | `InfiniteAmmo` | 0 | 0 or 1 |
| Infinite T-ENG | `InfiniteTeng` | 0 | 0 or 1 |
| P2 Invulnerable | `P2Invuln` | 0 | 0 or 1 |
| Friendly Fire | `FriendlyFire` | 0 | 0 or 1 |
| P1 Infinite HP | `P1InfiniteHP` | 0 | 0 or 1 |
| P1 Unaffected | `P1Unaffected` | 0 | 0 or 1 |
| Pull P2 After Cutscene | `PullP2Cutscene` | 1 | 0 or 1 |
| LB Pull Partner (P1/P2) | `LbPullP2` | 1 | 0 or 1 |
| Brightness (%) | `Brightness` | 100 | 30 – 150 |
| Gamma | `Gamma` | 1.00 | 0.60 – 3.00 |
| Highlight Limit (%) | `Highlight` | 100 | 40 – 100 |
| White Balance (K) | `WhiteBalance` | 6500 | 3500 – 9500 |
| HDR | `Hdr` | 0 (Low) | 0=Low, 1=Medium, 2=High |

- `[net] Split=1` enables local split-screen mode and disables networking.
- Logs: `lp1coop.log` next to the game, plus `lp1crash_<pid>.dmp` / `lp1ring_<pid>.log` on failure.

### Build from source
Requires Visual Studio 2022 Build Tools (x86 `cl.exe`):
```bat
cd src
build.bat
```
Output: `src\dinput8.dll`. Uses vendored [MinHook](https://github.com/TsudaKageyu/minhook) under `third_party/minhook` (BSD-2-Clause).

### Known issues
- **P2 radar**: the circle/indicator draws but contacts/markers are often missing.
- **P2 T-ENG**: may not drain for P2 (P1 drains normally).
- **HDR**: configurable in F9; may require a restart.
- DX10 executable is not supported.
- Experimental mod — save/stability issues are possible; keep backups.

### Support
See [SUPPORT.md](SUPPORT.md) or the support page: https://anoos1987.github.io/lp1-colonies-coop/
- Optional Ko-fi: https://ko-fi.com/anoos1987
- Bug reports & ideas: [Issues](../../issues)

---

## AI Disclosure

**Built with AI / مبني بمساعدة الذكاء الاصطناعي**

- The mod source code (`src/lp1coop.cpp`), reverse-engineering offsets, crash fixes, options menu, documentation and build scripts were generated with the help of an AI coding agent (**OpenCode** using **DeepSeek V4.1 Flash**).
- A human author (Anas) set the goals, made design decisions, tested builds live, reported bugs and verified fixes.
- AI can make mistakes: the software is provided "as is" without warranty (see `LICENSE`). Always keep backups of game files and saves.

## License
- Project code: MIT — see [LICENSE](LICENSE).
- MinHook (under `third_party/minhook`): BSD 2-Clause — see `third_party/minhook/LICENSE.txt`.
- Unofficial fan project, not affiliated with or endorsed by Capcom. Lost Planet is a trademark of its respective owner. No game files are included.
