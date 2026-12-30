# Support / الدعم

> ⚠️ **تنبيه**: هذا المود تجريبي ومبني بمساعدة الذكاء الاصطناعي، وقد يحتوي على أخطاء (bugs) أو انهيارات أو مشاكل عرض/حفظ. خذ نسخة احتياطية دائماً، وأبلغ عن أي مشكلة مع `lp1coop.log`.
> This is an experimental AI-assisted mod that may contain bugs, crashes or display/save issues. Always keep backups and report problems with `lp1coop.log`.

## Help & Troubleshooting / المساعدة وحل المشاكل

Before opening an issue, please check:

1. **You are launching `LostPlanetColoniesDX9.exe`** (not the DX10 exe).
2. `lp1coop.ini` is in the game folder next to the exe and contains:
   ```ini
   [net]
   Split=1
   ```
3. **Two monitors**: the game window must span 3840×1080. The mod does this automatically in two-monitor mode. On a single monitor, set `Screens=1` or use the F8 menu → Screen Layout.
4. **Antivirus / Windows Defender** may block or quarantine `dinput8.dll` because it is a proxy/hooking DLL. Add the game folder to exclusions or build it yourself from `src/`.
5. **Controllers**: P1 = XInput pad 0, P2 = XInput pad 1. Make sure both are connected before the mission starts.
6. **Crashes**: check `lp1coop.log`, `lp1crash_<pid>.dmp` and `lp1ring_<pid>.log` in the game folder.

### Reporting a bug / الإبلاغ عن مشكلة
Open an issue on GitHub and include:
- What happened and what you expected.
- Game executable (DX9/DX10) and where you downloaded the mod.
- Your `lp1coop.ini` and the last relevant lines of `lp1coop.log`.
- Screenshot/photo of the problem if possible (for display/layout issues, mention your monitor resolution and layout).

Please do **not** upload copyrighted game files or full save files.

## Supporting the project / دعم المشروع

This is a free, open-source fan project. Ways to support it:

- ⭐ **Star the repository** and share it with other Lost Planet fans.
- 🐞 **Report bugs** and help test new game builds.
- 📝 **Improve docs / translations** with a pull request.
- ☕ **Ko-fi (optional donation)**: https://ko-fi.com/anoos1987 — دعم اختياري لتطوير المود واستمراره.
- 🐞 **Report bugs / اقتراحات**: https://github.com/anoos1987/lp1-colonies-coop/issues

Support page: https://anoos1987.github.io/lp1-colonies-coop/
