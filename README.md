# AnyMoon Remote Desktop

**Lightweight, fast, self-hostable native remote desktop powered by MoonRTC.**
Direct peer-to-peer WebRTC over UDP with automatic encrypted WSS fallback when a firewall blocks UDP.

---

## English

### Highlights
- **Ultra-lightweight native Windows app (~1.3 MB):** No Electron, no Node.js runtime, no Python, no FFmpeg on the host machine.
- **Direct P2P First (Zero-Relay):** Uses STUN/ICE over UDP for low-latency H.264/HEVC remote control — zero media bandwidth passes through the signaling server on normal networks.
- **Automatic Firewall Fallback:** If a strict firewall completely blocks UDP, AnyMoon seamlessly falls back to an encrypted outbound WebSocket tunnel (`WSS`) with adaptive `1440px` JPEG compression and unchanged-frame skipping.
- **Device ID + 4-Digit PIN & Accept/Decline Popup:** Connect by 9-digit Device ID; host gets a modern Accept/Decline prompt showing the caller's username, or connect directly with the 4-digit PIN.
- **Modern UI:** Rounded corners (Windows 11 DWM + Windows 10 fallback), dark/light/system themes, Favorites, live Search bar, 3-dots card menu (`Connect`, `Set Name`, `Copy ID`, `Favorite`, `Delete`), multi-monitor switching (`1` / `2` icon badges with zero re-Accept), native cursor overlay, clipboard sync, remote audio, and screenshot capture.
- **Self-Hosted Server Support:** Built-in server URL is hidden in Settings; enter your own `wss://...` server URL anytime or click **`Default`** to revert.
- **Built-in Auto-Updater & Standard Installer:** Packaged with Inno Setup 6 (`unins000.exe`, Programs & Features entry, Desktop shortcut).

### Download (Windows x64)
Download the latest release (`v2.0.10`) from the **Releases** page:
- **`AnyMoon-Setup.exe`** — Standard Inno Setup installer (recommended)
- **`AnyMoon-windows-x64-portable.zip`** — Portable build (`AnyMoon.exe` + `Web/`)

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
cmake -G Ninja -S windows -B windows/.build-x64 -DCMAKE_BUILD_TYPE=Release -DANYMOON_VERSION=2.0.10
cmake --build windows/.build-x64 --target AnyMoon sync_web --parallel
& "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe" windows\installer\AnyMoon.iss
```

### Project Structure
- `windows/` — Native Win32/Direct2D UI, host service, auto-updater, and Inno Setup script (`AnyMoon.iss`)
- `moonrtc/` — Pure C11 WebRTC/ICE/STUN/DTLS/SRTP core
- `shared/` — Shared C modules (`AnyRendezvous`, `AnyOpus`, `MiniQr`)
- `rendezvous-server/` — Zero-dependency Node.js signaling server, web portal, `install.sh`, and update manifest host
- `web/` — Local/LAN viewer assets

---

## فارسی (Persian)

**ریموت دسکتاپ سبک، سریع و قابل میزبانی روی سرور شخصی با هسته MoonRTC.**
اتصال مستقیم Peer-to-Peer روی UDP همراه با فالبک خودکار رمزگذاری‌شده (`WSS`) در صورت بسته بودن UDP توسط فایروال.

### ویژگی‌ها
- **فوق‌العاده سبک (~1.3 MB):** بدون نیاز به Electron، Node.js، Python یا FFmpeg روی سیستم کاربر.
- **اتصال مستقیم P2P (صفر مصرف سرور در حالت عادی):** انتقال تصویر/صدا/ورودی مستقیم بین دو سیستم روی UDP.
- **فالبک خودکار پشت فایروال‌های بسته:** در صورت بسته بودن کامل UDP، سیستم مقصد خودکار از طریق اتصال خروجی `WSS` ارتباط را برقرار می‌کند (با بهینه‌سازی `1440px` JPEG و حذف ارسال فریم‌های تکراری).
- **Device ID + رمز ۴ رقمی و پاپ‌آپ Accept/Decline:** نمایش نام کاربر درخواست‌دهنده روی سیستم مقصد، یا ورود مستقیم با رمز ۴ رقمی.
- **رابط کاربری مدرن:** لبه‌های گرد (کرو) در ویندوز ۱۱ و ۱۰، تم روشن/تیره/سیستم، بخش علاقه‌مندی‌ها (`Favorites`)، نوار جستجوی زنده، منوی ۳ نقطه روی هر کارت (`Connect`، `Set Name`، `Copy ID`، `Favorite`، `Delete`)، سوییچ بین چند مانیتور بدون نیاز به Accept مجدد، نشانگر موس واقعی، انتقال صدا و کلیپ‌بورد.
- **پشتیبانی از سرور شخصی:** آدرس سرور پیش‌فرض در تنظیمات نمایش داده نمی‌شود؛ هر کاربری می‌تواند آدرس `wss://...` سرور خودش را وارد و **`Save`** کند یا با دکمه **`Default`** به پیش‌فرض برگردد.
- **آپدیت خودکار و اینستالر استاندارد (Inno Setup):** دارای `unins000.exe` مستقل، شورتکات دسکتاپ و ثبت کامل در `Programs and Features`.

### دانلود نسخه آماده (ویندوز ۶۴ بیتی)
آخرین نسخه (`v2.0.10`) را از بخش **Releases** دانلود کنید:
- **`AnyMoon-Setup.exe`** — فایل نصبی استاندارد (پیشنهادی)
- **`AnyMoon-windows-x64-portable.zip`** — نسخه پرتابل (`AnyMoon.exe` + `Web/`)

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
cmake -G Ninja -S windows -B windows/.build-x64 -DCMAKE_BUILD_TYPE=Release -DANYMOON_VERSION=2.0.10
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

### License
AGPL-3.0-or-later — See [LICENSE](LICENSE).
