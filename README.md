# ESP32-S3 Super Mini — Chuyển Bàn Phím USB Có Dây Thành Không Dây (BLE)

Dự án dùng **ESP32-S3 Super Mini** làm bộ chuyển đổi **USB Host → Bluetooth Low Energy (BLE HID Keyboard)**, giúp biến bàn phím USB có dây thành bàn phím không dây kết nối với máy tính (Windows / macOS) và hiển thị mức pin **100%**.

---

## 1. Sơ đồ đấu chân (USB Bàn Phím ↔ ESP32-S3 Super Mini)

| Tín hiệu USB | Màu dây chuẩn | Chân ESP32-S3 Super Mini | Ghi chú |
| :--- | :--- | :--- | :--- |
| **VBUS (+5V)** | **Đỏ (Red)** | **5V** | Cấp nguồn +5V cho bàn phím |
| **GND** | **Đen (Black)** | **GND** | Mass chung |
| **D-** | **Trắng (White)** | **GPIO 19** | Chân USB OTG D- phần cứng của ESP32-S3 |
| **D+** | **Xanh lá (Green)** | **GPIO 20** | Chân USB OTG D+ phần cứng của ESP32-S3 |
| *Shield (tùy chọn)* | *Lưới bọc kim loại* | *GND (hoặc bỏ trống)* | Chống nhiễu cho dây cáp |

### Sơ đồ minh họa

```text
  [ BÀN PHÍM USB ]                   [ ESP32-S3 SUPER MINI ]
  ┌──────────────┐                   ┌─────────────────────┐
  │ VBUS  (Đỏ)   ├───────────────────┤ 5V                  │
  │ GND   (Đen)  ├───────────────────┤ GND                 │
  │ D-    (Trắng)├───────────────────┤ GPIO 19             │
  │ D+    (Xanh) ├───────────────────┤ GPIO 20             │
  └──────────────┘                   └─────────────────────┘
                                               ▲
                                               │ Cấp nguồn 5V
                                     ┌─────────┴─────────┐
                                     │ Nguồn 5V / Pin    │
                                     │ (5V → 5V, GND→GND)│
                                     └───────────────────┘
```

> **Lưu ý về màu dây:** 95% dây cáp USB dùng chuẩn màu **Đỏ (+5V) – Trắng (D-) – Xanh lá (D+) – Đen (GND)**. Nếu dây bàn phím của bạn dùng màu khác, hãy đo thông mạch từ đầu jack USB-A (nhìn vào mặt tiếp điểm đồng, từ trái sang phải: Chân 1 = `5V`, Chân 2 = `D-`, Chân 3 = `D+`, Chân 4 = `GND`).

---

## 2. Lưu ý cấp nguồn & chống xung đột chân USB

- **Không cắm cổng USB-C của ESP32-S3 vào cổng USB máy tính khi đang nối bàn phím vào GPIO 19/20**, vì cổng USB-C trên mạch Super Mini đấu song song trực tiếp với `GPIO 19` và `GPIO 20` (sẽ gây xung đột đường dữ liệu D+/D-).
- **Cách cấp nguồn khi chạy không dây:**
  - Dùng pin Li-ion / LiPo 3.7V qua mạch sạc + tăng áp lên **5V** (ví dụ TP4056 + mạch boost 5V, dòng ra tối thiểu 500mA nếu bàn phím có LED), nối vào chân **5V** và **GND** của ESP32-S3.
  - Hoặc cấp nguồn từ củ sạc / sạc dự phòng 5V (cáp chỉ cấp nguồn, không truyền dữ liệu).

---

## 3. Cài đặt Arduino IDE để nạp code

Sử dụng file code chính: `keyboard_wideless.ino` (tương thích ESP32 Arduino Core 3.x, không cần cài thêm thư viện ngoài).

Chọn trong menu **Tools**:
- **Board:** `ESP32S3 Dev Module`
- **USB CDC On Boot:** `Disabled` *(bắt buộc tắt để không xung đột với USB Host)*
- **USB Mode:** `Hardware CDC and JTAG`

### Cách nạp lại code về sau
Vì khi chạy bình thường ESP32-S3 chuyển cổng USB sang chế độ **USB Host**, lần sau muốn nạp lại code qua cáp USB-C:
1. Ngắt dây bàn phím khỏi `GPIO 19` và `GPIO 20`.
2. **Nhấn giữ nút `BOOT`** trên ESP32-S3 Super Mini.
3. Cắm cáp USB-C vào máy tính (hoặc bấm nhả nút `RST` khi vẫn đang giữ `BOOT`).
4. Thả nút `BOOT` → chọn cổng COM và bấm **Upload** như bình thường.

---

## 4. Kết nối với máy tính

1. Cấp nguồn 5V cho ESP32-S3 (đã nối sẵn bàn phím USB).
2. Trên máy tính vào **Settings → Bluetooth & devices → Add device → Bluetooth**.
3. Chọn **`ESP32-S3 Keyboard`** để ghép đôi.
4. Sau khi kết nối thành công, máy tính sẽ hiển thị trạng thái **Connected**, mức pin **100%** và bạn có thể gõ phím ngay lập tức.
