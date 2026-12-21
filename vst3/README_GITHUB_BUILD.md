# Hướng dẫn build MeLửa-dyne (ARA2 VST3 cho Cubase) trên GitHub

Bạn **KHÔNG cần cài Visual Studio 2022 hay Xcode** trên máy tính! File `.github/workflows/build-ara-vst3.yml` đã được cấu hình sẵn để **GitHub Actions tự động biên dịch ra file `.vst3` cho cả Windows lẫn macOS miễn phí**.

## Các bước build trên GitHub (chỉ mất ~5 phút)

### Bước 1: Tạo Repository mới trên GitHub
1. Vào [github.com/new](https://github.com/new).
2. Đặt tên repo (ví dụ: `toneblob-ara-vst3`), chọn **Public** (hoặc Private), bấm **Create repository**.

### Bước 2: Giải nén file ZIP và đẩy code lên GitHub
Mở Terminal / CMD ngay bên trong thư mục vừa giải nén và chạy:

```bash
git init
git add .
git commit -m "Initial ARA2 VST3 project"
git branch -M main
git remote add origin https://github.com/TEN_USER_CUA_BAN/toneblob-ara-vst3.git
git push -u origin main
```

*(Lưu ý: đảm bảo thư mục ẩn `.github/workflows/build-ara-vst3.yml` cũng được push lên repo!)*

### Bước 3: Tải file `.vst3` đã build xong
1. Mở repo trên GitHub → chuyển sang tab **Actions**.
2. Bạn sẽ thấy workflow **Build MeLửa-dyne** đang tự chạy song song cho **Windows_x64** và **macOS_Universal** (mất khoảng 5–10 phút).
3. Khi hiện dấu tích xanh, bấm vào lần chạy đó → cuộn xuống mục **Artifacts**.
4. Tải về file `MeLuadyne_v1.0.0_ARA2_VST3_Windows_x64.zip` (hoặc bản macOS).

### Bước 4: Cài vào Cubase & dùng chế độ ARA2 (như Melodyne)
1. Giải nén thư mục `MeLửa-dyne.vst3` vừa tải:
   - **Windows**: Copy vào `C:\Program Files\Common Files\VST3\`
   - **macOS**: Copy vào `~/Library/Audio/Plug-Ins/VST3/`
2. Mở **Cubase** (12 / 13 / 14) → **Studio → VST Plug-in Manager → Rescan**.
3. Chọn 1 đoạn Audio Event vocal trong Cubase → vào menu **Audio → Extensions → MeLửa-dyne**!
   Plugin sẽ tự mở ở **Lower Zone** dưới dạng **ARA2 Extension** giống hệt Melodyne (chỉnh trực tiếp không cần thu lại realtime).

## Chạy lại build thủ công
Trong GitHub → tab **Actions** → chọn workflow → bấm **Run workflow** bất kỳ lúc nào sau khi bạn chỉnh sửa code C++ trong `Source/`.
