# AnyMoon Self-Hosted Server (`rendezvous-server`)

سرور سبک و **Zero-Relay** (فقط سیگنالینگ و مدیریت Device ID — هیچ ترافیک تصویر/صدا از سرور رد نمی‌شود).

## پیش‌نیاز
- یک سرور لینوکس (Ubuntu 20.04/22.04/24.04 یا Debian)
- پورت دلخواه (مثلاً `2053` یا هر پورت آزاد دیگر — نیازی به `443` یا `8443` نیست!)
- در صورت استفاده از HTTPS/WSS: یک دامنه که به IP سرور اشاره کند.

## نصب با یک دستور (`install.sh`)
کل پوشه `rendezvous-server` را روی سرور آپلود کنید:

```bash
scp -r rendezvous-server root@YOUR_SERVER_IP:/tmp/anymoon-server
ssh root@YOUR_SERVER_IP "cd /tmp/anymoon-server && sudo bash install.sh"
```

در حین نصب، اسکریپت از شما می‌پرسد:
1. **دامنه** (یا Enter برای استفاده مستقیم از IP)
2. **پورت دلخواه** (پیش‌فرض `2053` — هر پورتی خواستید بزنید)
3. تنظیم خودکار **Nginx + SSL (Let's Encrypt)** در صورت وارد کردن دامنه

در پایان نصب، دقیقاً این آدرس‌ها چاپ می‌شوند:
- **Server URL (برای تنظیمات برنامه AnyMoon):**
  `wss://YOUR_DOMAIN:PORT/ws`
- **Web Portal:**
  `https://YOUR_DOMAIN:PORT/`

## تنظیم در برنامه ویندوزی AnyMoon
1. برنامه **AnyMoon** را باز کنید.
2. روی آیکون **چرخ‌دنده (Settings)** پایین سمت راست کلیک کنید.
3. به بخش **Self-Hosted Server → Server URL (WSS)** بروید.
4. آدرس چاپ‌شده در پایان نصب را وارد کرده و روی **Save** بزنید.

## تغییر پورت در آینده
- فایل `/opt/anymoon-server/.env` را ویرایش کنید (`EXT_PORT` و `PORT`).
- اگر از Nginx استفاده می‌کنید، عدد `listen` را در `/etc/nginx/sites-available/anymoon-server.conf` هم عوض کنید.
- سپس اجرا کنید:
  ```bash
  sudo systemctl restart anymoon-server nginx
  ```

## مدیریت سرویس
```bash
# وضعیت
sudo systemctl status anymoon-server

# مشاهده لاگ‌ها
sudo journalctl -u anymoon-server -f

# ری‌استارت
sudo systemctl restart anymoon-server
```

## ساختار پوشه
- `src/` — هسته Node.js سرور سیگنالینگ (بدون وابستگی سنگین)
- `web-portal/` — صفحه وب سبک اتصال با Device ID و HUD شیشه‌ای
- `updates/` — محل قرارگیری `latest.json`، `AnyMoon-Setup.exe` و `AnyMoon-windows-x64-portable.zip` برای آپدیت خودکار
- `install.sh` — اسکریپت نصب خودکار روی لینوکس
