# AnyMoon Remote Desktop

**Lightweight, fast, self-hostable native remote desktop powered by MoonRTC.**
Direct peer-to-peer WebRTC over UDP with automatic encrypted WSS fallback when a firewall blocks UDP.

**Created & Maintained by [Mahdiyar Shabpiray](https://github.com/mahdiyar-shabpiray) (مهدی یار شب پیرای)**

---

## English

### Highlights
- **Ultra-lightweight native Windows app (~1.3 MB):** No Electron, no Node.js runtime, no Python, no FFmpeg on the host machine.
- **Direct P2P First (Zero-Relay):** Uses STUN/ICE over UDP for low-latency H.264/HEVC remote control — zero media bandwidth passes through the signaling server on normal networks.
- **Automatic Firewall Fallback:** If a strict firewall completely blocks UDP, AnyMoon seamlessly falls back to an encrypted outbound WebSocket tunnel (`WSS`) with adaptive `1440px` JPEG compression and unchanged-frame skipping.
- **Device ID + 4-Digit PIN & Accept/Decline Popup:** Connect by 9-digit Device ID; host gets a modern Accept/Decline prompt showing the caller's username, or connect directly with the 4-digit PIN.
- **Modern UI (`#03827C` Teal + Light Default):** Clean rounded corners (Windows 11 DWM + Windows 10 fallback), Light default theme (Dark/System selectable in Settings), 3-column vertical Recent Connections cards with hover scale-up & animated connecting border, Favorites, live Search bar, ID autocomplete, 3-dots card menu, and Direct2D vector alert popups.
- **Full Remote Viewer HUD:** Multi-monitor switching (`1` / `2` icon badges), **Screen Recording** (saves directly to `Documents\AnyMoon Recorder` with live timer & `Open Folder` toast), **Live Microphone** (voice to remote speakers + mixed into recordings), Remote Unlock across Windows Lock Screen & closed RDP sessions, Remember Password, two-way clipboard sync, native cursor overlay, and screenshot capture.
- **Self-Hosted Server Support:** Built-in server URL is hidden in Settings; enter your own `wss://...` server URL anytime or click **`Default`** to revert.
- **Automatic Live Updates & Standard Installer:** Checks & updates automatically when idle (even if the app is already open) and relaunches cleanly; packaged with Inno Setup 6 (`unins000.exe`, Programs & Features entry, Desktop shortcut).

### Download (`v2.0.46` — Windows, Linux, macOS & Server)
Download the latest release (`v2.0.46`) from the [Releases](https://github.com/mahdiyar-shabpiray/anymoon/releases/latest) page:
- **Windows x64:** `AnyMoon-Setup.exe` (installer, recommended) or `AnyMoon-windows-x64-portable.zip` (portable)
- **Linux x64:** `AnyMoon-linux-x64.tar.gz`
- **macOS (Apple Silicon arm64):** `AnyMoon-macos-2.0.44-arm64.dmg` or `.zip`
- **Self-Hosted Server:** `AnyMoon-server-2.0.44.tar.gz` (or directly from `rendezvous-server/` in this repo)

### Self-Hosted Server Setup (Linux)
Deploy your own lightweight signaling server (`rendezvous-server/`) on any Ubuntu/Debian VPS using **any free port** (no need to occupy `443` or `8443`):

```bash
scp -r rendezvous-server root@YOUR_SERVER_IP:/tmp/anymoon-server
ssh root@YOUR_SERVER_IP "cd /tmp/anymoon-server && sudo bash install.sh"
```

The interactive installer asks for your **domain (or IP)** and **custom port**, installs Node.js if missing, configures a `systemd` service (`anymoon-server`), sets up optional Nginx + Let's Encrypt SSL, and prints your exact ready-to-paste URL:

```text
wss://YOUR_DOMAIN:PORT/ws
```

Paste it into **AnyMoon → Settings → Self-Hosted Server → Server URL (WSS)** and click **`Save`**. Click **`Default`** anytime to revert.

### Build from Source (Windows x64)
Requirements:
- Visual Studio 2022 Build Tools (MSVC x64 + Windows SDK)
- CMake 3.24+ & Ninja
- Inno Setup 6 (optional, for building `AnyMoon-Setup.exe`)

```powershell
cmake -G Ninja -S windows -B windows/.build-x64 -DCMAKE_BUILD_TYPE=Release -DANYMOON_VERSION=2.0.44
cmake --build windows/.build-x64 --target AnyMoon sync_web --parallel
& "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" windows\installer\AnyMoon.iss
```

### Project Structure
- `windows/` — Native Win32/Direct2D UI, host service, auto-updater, and Inno Setup script (`AnyMoon.iss`)
- `moonrtc/` — Pure C11 WebRTC/ICE/STUN/DTLS/SRTP core
- `shared/` — Shared C modules (`AnyRendezvous`, `AnyOpus`, `MiniQr`)
- `rendezvous-server/` — Zero-dependency Node.js signaling server, web portal, `install.sh`, and update manifest host
- `web/` — Local/LAN viewer assets

### Author
- **Mahdiyar Shabpiray** — GitHub: [@mahdiyar-shabpiray](https://github.com/mahdiyar-shabpiray)
- Repository: [github.com/mahdiyar-shabpiray/anymoon](https://github.com/mahdiyar-shabpiray/anymoon)

---

## فارسی (Persian)

**ریموت دسکتاپ سبک، سریع و قابل میزبانی روی سرور شخصی با هسته MoonRTC.**
اتصال مستقیم Peer-to-Peer روی UDP همراه با فالبک خودکار رمزگذاری‌شده (`WSS`) در صورت بسته بودن UDP توسط فایروال.

### ویژگی‌ها
- **فوق‌العاده سبک (~1.3 MB):** بدون نیاز به Electron، Node.js، Python یا FFmpeg روی سیستم کاربر.
- **اتصال مستقیم P2P (صفر مصرف سرور در حالت عادی):** انتقال تصویر/صدا/ورودی مستقیم بین دو سیستم روی UDP.
- **فالبک خودکار پشت فایروال‌های بسته:** در صورت بسته بودن کامل UDP، سیستم مقصد خودکار از طریق اتصال خروجی `WSS` ارتباط را برقرار می‌کند (با بهینه‌سازی `1440px` JPEG و حذف ارسال فریم‌های تکراری).
- **Device ID + رمز ۴ رقمی و پاپ‌آپ Accept/Decline:** نمایش نام کاربر درخواست‌دهنده روی سیستم مقصد، یا ورود مستقیم با رمز ۴ رقمی.
- **رابط کاربری مدرن (`#03827C` و تم روشن پیش‌فرض):** لبه‌های گرد در ویندوز ۱۱ و ۱۰، تم روشن پیش‌فرض (قابل تغییر به Dark/System)، کارت‌های ۳ ستونه و عمودی Recent Connections با انیمیشن بزرگ شدن در هاور و انیمیشن دور کادر هنگام اتصال، علاقه‌مندی‌ها (`Favorites`)، جستجوی زنده، پیشنهاد خودکار ID، و پاپ‌آپ‌های برداری Direct2D.
- **امکانات کامل پنجره ریموت:** سوییچ بین چند مانیتور بدون نیاز به Accept مجدد، **ضبط صفحه (Screen Recorder)** با ذخیره مستقیم در `Documents\AnyMoon Recorder`، **میکروفون زنده**، پشتیبانی از **باز کردن قفل ویندوز و اتصال بدون نیاز به باز بودن RDP**، ذخیره رمز عبور (`Remember password`)، کلیپ‌بورد دوطرفه، و اسکرین‌شات.
- **پشتیبانی از سرور شخصی:** آدرس سرور پیش‌فرض در تنظیمات نمایش داده نمی‌شود؛ هر کاربری می‌تواند آدرس `wss://...` سرور خودش را وارد و **`Save`** کند یا با دکمه **`Default`** به پیش‌فرض برگردد.
- **آپدیت خودکار هوشمند و اینستالر استاندارد (Inno Setup):** بررسی و به‌روزرسانی خودکار حتی هنگام باز بودن برنامه (در حالت بیکار) و باز شدن مجدد، دارای `unins000.exe` مستقل و حذف کامل هنگام Uninstall.

### دانلود نسخه آماده (`v2.0.46` — ویندوز، لینوکس، مک و سرور)
آخرین نسخه (`v2.0.46`) را از صفحه [Releases](https://github.com/mahdiyar-shabpiray/anymoon/releases/latest) دانلود کنید:
- **ویندوز ۶۴ بیتی:** `AnyMoon-Setup.exe` (نصاب پیشنهادی) یا `AnyMoon-windows-x64-portable.zip` (پرتابل)
- **لینوکس ۶۴ بیتی:** `AnyMoon-linux-x64.tar.gz`
- **مک (Apple Silicon arm64):** `AnyMoon-macos-2.0.44-arm64.dmg` یا `.zip`
- **سرور شخصی (Self-Hosted):** `AnyMoon-server-2.0.44.tar.gz` (و سورس کامل داخل پوشه `rendezvous-server/`)

### نصب سرور شخصی (لینوکس Ubuntu/Debian)
می‌توانید سرور سبک سیگنالینگ را روی هر **پورت دلخواه** (بدون نیاز به `443` یا `8443`) بالا بیاورید:

```bash
scp -r rendezvous-server root@YOUR_SERVER_IP:/tmp/anymoon-server
ssh root@YOUR_SERVER_IP "cd /tmp/anymoon-server && sudo bash install.sh"
```

اسکریپت نصب از شما **دامنه (یا IP)** و **پورت دلخواه** را می‌پرسد، سرویس `systemd` (`anymoon-server`) و در صورت نیاز **Nginx + SSL (Let's Encrypt)** را تنظیم می‌کند و در پایان دقیقاً آدرس آماده را نمایش می‌دهد:

```text
wss://YOUR_DOMAIN:PORT/ws
```

این آدرس را در برنامه **AnyMoon ← Settings ← Self-Hosted Server ← Server URL (WSS)** وارد کرده و **`Save`** بزنید. برای برگشت به سرور پیش‌فرض کافیست روی **`Default`** کلیک کنید.

### بیلد از سورس (ویندوز x64)
```powershell
cmake -G Ninja -S windows -B windows/.build-x64 -DCMAKE_BUILD_TYPE=Release -DANYMOON_VERSION=2.0.44
cmake --build windows/.build-x64 --target AnyMoon sync_web --parallel
& "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" windows\installer\AnyMoon.iss
```

### ساختار پروژه
- `windows/` — رابط کاربری Win32/Direct2D، سرویس ویندوز، آپدیتر و اسکریپت Inno Setup
- `moonrtc/` — هسته C11 برای WebRTC / ICE / STUN / DTLS / SRTP
- `shared/` — ماژول‌های مشترک C
- `rendezvous-server/` — سرور سیگنالینگ Node.js، وب‌پورتال، اسکریپت `install.sh` و فایل‌های آپدیت
- `web/` — رابط وب اتصال محلی (LAN)

---

### نویسنده / سازنده
- **مهدی یار شب پیرای (Mahdiyar Shabpiray)** — گیت‌هاب: [@mahdiyar-shabpiray](https://github.com/mahdiyar-shabpiray)
- مخزن رسمی پروژه: [github.com/mahdiyar-shabpiray/anymoon](https://github.com/mahdiyar-shabpiray/anymoon)

### License
AGPL-3.0-or-later — See [LICENSE](LICENSE).
