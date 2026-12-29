# LP1 Colonies — Local Split-Screen Campaign Co-op

**Lost Planet: Extreme Condition – Colonies Edition** (Steam app 45720, DirectX 9 executable)
Two-player **local split-screen co-op for the single-player campaign** on one PC, using two monitors (or one 1920×1080 screen split in halves) and two controllers.

> **Built with AI — تم تطوير هذا المشروع بالذكاء الاصطناعي**
> This project was created with AI assistance. The code, reverse-engineering research, debugging and documentation were produced by an AI coding agent (**OpenCode + DeepSeek V4.1 Flash**) under the direction, live testing and decisions of the human author. See [AI Disclosure](#ai-disclosure).

---

## العربية

### المميزات
- **طور الحملة تعاوني محلي بشخصيتين** في نفس اللعبة (نسخة DX9): اللاعب الأول (P1) بشاشته وذراع التحكم الأولى، واللاعب الثاني (P2) بشاشته وذراع التحكم الثانية.
- **شاشتان**: نافذة واحدة بدون إطار تمتد على الشاشتين (3840×1080)، P1 يسار و P2 يمين، وكل لاعب بشاشته الكاملة. أو شاشة واحدة مقسومة نصفين من قائمة F8.
- **القوائم والمشاهد السينمائية**: تُعرض 1920×1080 أصلية مكررة على الشاشتين بدون تمطيط، والتمدد الكبير فقط أثناء اللعب.
- **قائمة خيارات F8** تظهر على الشاشتين، وأي تعديل يتحفظ تلقائياً في `lp1coop.ini`:
  - سرعة اللاعب / سرعة الآلي (VS)
  - طول الخطاف وسرعة السحب في الهواء
  - مجال الرؤية FOV
  - مؤقت إخفاء الهود بعد آخر طلقة
  - قوة الطلقات (Shot Power)
  - Screen Layout (شاشة / شاشتين) و Swap Screens (تبديل P1/P2 بين الشاشتين)
  - Infinite Ammo / Infinite T-ENG / P2 Invulnerable / Friendly Fire
- هوك مستقل لهود كل لاعب، منع الود بين اللاعبين (قابل للإيقاف)، إصلاح مصدر تصويب P2، سحب الخطاف في الهواء وإفلاته بزر A، توافق مع مراحل الحملة وإعادة الظهور عند نقاط الحفظ.

### المتطلبات
- Windows 10/11 (64-bit) مع **Lost Planet Colonies** من Steam.
- تشغيل **`LostPlanetColoniesDX9.exe`** (نسخة DX9) — نسخة DX10 غير مختبرة.
- ذراعا تحكم (XInput) — اللاعب الأول يدخل كجهاز 0 والثاني كجهاز 1.
- شاشتان (الأفضل) أو شاشة واحدة بدقة 1920×1080.
- نسخة احتياطية من مجلد الحفظ قبل أول تشغيل (دائماً فكرة جيدة مع أي مود).

### التثبيت
1. حمّل أحدث إصدار من صفحة [Releases](../../releases) (ملف `dinput8.dll` و `lp1coop.ini`).
2. انسخهما إلى مجلد اللعبة بجانب `LostPlanetColoniesDX9.exe` (مثال: `D:\SteamLibrary\steamapps\common\Lost Planet Colonies\`).
   - إن كان لديك `dinput8.dll` قديم من نسخة سابقة، احتفظ بنسخة احتياطية منه أولاً.
3. تأكد أن `lp1coop.ini` يحتوي على:
   ```ini
   [net]
   Split=1
   ```
   (الملف المرفق في الإصدار مضبوط جاهزاً.)
4. شغّل `LostPlanetColoniesDX9.exe`. ستظهر قائمة اللعبة الرئيسية 1920×1080 على الشاشتين، وعند بدء المهمة تتحول إلى شاشة اللعب الممتدة.
5. اضغط **F8** في أي وقت لفتح/إغلاق قائمة الخيارات (الأسهم أعلى/أسفل للاختيار، يسار/يمين للتعديل).

> **ملاحظة أمان**: هذا الملف `dinput8.dll` هو مود يعمل بطريقة Proxy/هوكس داخل اللعبة، لذلك قد تظهر تحذيرات من مضاد الفيروسات. الكود المصدري كامل في هذا المستودع ويمكنك بناء الملف بنفسك.

### قائمة F8 والخيارات (`lp1coop.ini` → `[options]`)
| الخيار في القائمة | مفتاح INI | الافتراضي | المدى |
|---|---|---|---|
| Player Speed (x) | `PlayerSpeed` | 2.0 | 0.5 – 4.0 |
| VS Speed (x) | `VSSpeed` | 2.0 | 0.5 – 4.0 |
| Anchor Length | `AnchorLength` | 2400 | 1200 – 8000 |
| FOV (deg) | `Fov` | 75 | 50 – 120 |
| HUD Hide (sec) | `HudHideSec` | 1.0 | 0 – 10 (0 = لا يختفي) |
| Air Pull Speed | `AirPullSpeed` | 45 | 20 – 150 |
| Shot Power (x) | `ShotPower` | 1.0 | 1.0 – 10.0 |
| Screen Layout | `Screens` | 2 | 1 أو 2 |
| Swap Screens | `SwapScreens` | 0 | 0 أو 1 |
| Infinite Ammo | `InfiniteAmmo` | 1 | 0 أو 1 |
| Infinite T-ENG | `InfiniteTeng` | 1 | 0 أو 1 |
| P2 Invulnerable | `P2Invuln` | 1 | 0 أو 1 |
| Friendly Fire | `FriendlyFire` | 0 | 0 أو 1 |

- `[net] Split=1` يفعّل وضع الشاشة المقسومة المحلي (يعطّل كود الشبكة القديم).
- ملفات السجل: `lp1coop.log` في مجلد اللعبة (يُكتب فوقه/يُضاف إليه)، وعند الانهيار `lp1crash_<pid>.dmp` و `lp1ring_<pid>.log`.

### البناء من المصدر
المتطلبات: Visual Studio 2022 Build Tools (أداة `cl.exe` لـ x86).
```bat
cd src
build.bat
```
ينتج `src\dinput8.dll`. المشروع يستخدم [MinHook](https://github.com/TsudaKageyu/minhook) (مضمن في `third_party/minhook` بترخيص BSD-2-Clause).

### المشاكل المعروفة
- نسخة DX10 (`LostPlanetColoniesDX10.exe`) غير مدعومة حالياً.
- اللعب الجماعي عبر الشبكة/الإنترنت غير مفعّل في وضع الشاشة المقسومة (بقايا كود شبكة قديمة موجودة لكنها غير مستهدفة).
- اللعبة تحفظ تلقائياً بشكل مشترك بين اللاعبين لأنها نفس العملية؛ احتفظ بنسخة احتياطية من الحفظ.
- تحديثات اللعبة أو اختلاف نسخة EXE قد تغيّر العناوين الداخلية (Offsets) وتمنع المود من العمل.

### الدعم
راجع [SUPPORT.md](SUPPORT.md) أو صفحة الدعم: https://anoos1987.github.io/lp1-colonies-coop/

- ☕ دعم اختياري عبر Ko-fi: https://ko-fi.com/anoos1987
- 🐞 بلاغات المشاكل والأفكار: [Issues](../../issues)

---

## English

### Features
- **Local split-screen 2-player campaign co-op** in one game process (DX9 build): P1 on their monitor/pad, P2 on theirs.
- **Two monitors**: one borderless 3840×1080 window spanning both screens (P1 left, P2 right, full screen each). One-monitor split layout is also available from the F8 menu.
- **Menus & cutscenes**: rendered natively at 1920×1080 and mirrored (DWM thumbnail) onto both monitors without stretching; the wide span is used only during active gameplay.
- **F8 options overlay** (shown on both monitors, auto-saved to `lp1coop.ini`): player/VS speed, anchor length, air pull speed, FOV, HUD auto-hide delay, shot power, screen layout, swap screens, infinite ammo, infinite T-ENG, P2 invulnerability, friendly fire.
- Per-player HUD isolation, optional friendly-fire blocking, P2 shot-origin and camera fixes, in-air grapple pull with A-button release, checkpoint/stage-transition recovery.

### Requirements
- Windows 10/11, **Lost Planet: Extreme Condition – Colonies Edition** (Steam app 45720).
- Launch **`LostPlanetColoniesDX9.exe`** (DX9 build; the DX10 build is untested).
- Two XInput controllers (P1 = pad 0, P2 = pad 1).
- Two monitors recommended (or one 1920×1080 monitor).
- Back up your save folder first.

### Install
1. Download the latest [Release](../../releases) (`dinput8.dll` + `lp1coop.ini`).
2. Copy both into the game folder next to `LostPlanetColoniesDX9.exe`. Back up any existing `dinput8.dll` first.
3. Make sure `lp1coop.ini` has `[net] Split=1` (the bundled one is already configured).
4. Launch `LostPlanetColoniesDX9.exe`, then press **F8** to open the options menu.

### Build from source
Requires Visual Studio 2022 Build Tools (x86 `cl.exe`). Run `src\build.bat`; output is `src\dinput8.dll`.
Uses vendored [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause, see `third_party/minhook/LICENSE.txt`).

### Support
See [SUPPORT.md](SUPPORT.md) or the support page: https://anoos1987.github.io/lp1-colonies-coop/

- ☕ Optional donation via Ko-fi: https://ko-fi.com/anoos1987
- 🐞 Bug reports & ideas: [Issues](../../issues)

---

## AI Disclosure

**Built with AI / تم تطوير هذا المشروع بالذكاء الاصطناعي**

- The mod source code (`src/lp1coop.cpp`), reverse-engineering of game function offsets, crash fixes, option menu, documentation and build scripts were generated with the help of an AI coding agent (**OpenCode** using the **DeepSeek V4.1 Flash** model).
- A human author (Anas) set the goals and requirements, made design decisions, tested builds live in the game, reported bugs and verified fixes.
- AI can make mistakes: the software is provided "as is" without warranty (see `LICENSE`). Always keep backups of your game files and saves.

## License
- Project code: MIT — see [LICENSE](LICENSE).
- MinHook (under `third_party/minhook`): BSD 2-Clause — see `third_party/minhook/LICENSE.txt`.
- This project is unofficial and is not affiliated with or endorsed by Capcom. Lost Planet is a trademark of its respective owner. No game files are included in this repository.
