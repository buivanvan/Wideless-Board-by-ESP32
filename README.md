<img width="1375" height="629" alt="image" src="https://github.com/user-attachments/assets/c6c219b9-815b-4a4d-8bcd-fa2b2d4b7d00" />

# ESP32-S3 Super Mini — Chuyển Bàn Phím USB Có Dây Thành Không Dây (BLE)

Dự án dùng **ESP32-S3 Super Mini** làm bộ chuyển đổi **USB Host → Bluetooth Low Energy (BLE HID Keyboard)**, giúp biến bàn phím USB có dây thành bàn phím không dây kết nối với máy tính (Windows / macOS) và hiển thị mức pin **100%**.

---

## 1. Sơ đồ đấu chân (USB Bàn Phím ↔ ESP32-S3 Super Mini)

> **Quan trọng:** Trên mạch **ESP32-S3 Super Mini**, hai chân **GPIO 19 (`D-`)** và **GPIO 20 (`D+`)** **không có trên hàng chân cắm 2 bên**, mà được nối trực tiếp vào **cổng USB-C** trên mạch.

Vì vậy, bạn kết nối bàn phím USB vào **cổng USB-C của ESP32-S3 Super Mini** theo 1 trong 2 cách sau:

- **Cách 1 (Khuyên dùng — không cần hàn D+/D-):** Cắm một **đầu chuyển OTG USB-C (đực) → USB-A (cái)** vào cổng USB-C của ESP32-S3, rồi cắm bàn phím vào đó.
- **Cách 2 (Cắt dây bàn phím để nhét gọn vào vỏ):** Hàn 4 dây bàn phím vào 1 **đầu jack USB-C đực 4 chân (V, G, D-, D+)** rồi cắm vào cổng USB-C của ESP32-S3.

| Tín hiệu USB | Màu dây chuẩn | Vị trí nối trên ESP32-S3 Super Mini | Ghi chú |
| :--- | :--- | :--- | :--- |
| **VBUS (+5V)** | **Đỏ (Red)** | **Chân 5V** (nối chung nguồn +5V) | Cấp nguồn +5V cho bàn phím & ESP32-S3 |
| **GND** | **Đen (Black)** | **Chân GND** | Mass chung |
| **D-** | **Trắng (White)** | **Chân D- của cổng USB-C** *(nội bộ là GPIO 19)* | Nối qua đầu chuyển OTG hoặc jack USB-C đực |
| **D+** | **Xanh lá (Green)** | **Chân D+ của cổng USB-C** *(nội bộ là GPIO 20)* | Nối qua đầu chuyển OTG hoặc jack USB-C đực |
| *Shield (tùy chọn)* | *Lưới bọc kim loại* | *GND (hoặc bỏ trống)* | Chống nhiễu cho dây cáp |

### Sơ đồ minh họa

```text
  [ BÀN PHÍM USB ]          [ ĐẦU CHUYỂN OTG / JACK USB-C ]     [ ESP32-S3 SUPER MINI ]
  ┌──────────────┐          ┌─────────────────────────────┐     ┌─────────────────────┐
  │ D-    (Trắng)├──────────┤ D-  (GPIO 19 nội bộ)        ├═════╡ Cổng USB-C          │
  │ D+    (Xanh) ├──────────┤ D+  (GPIO 20 nội bộ)        ├═════╡ (USB OTG Host)      │
  │ GND   (Đen)  ├────┬─────┤ GND                         │     │                     │
  │ VBUS  (Đỏ)   ├──┐ │     └─────────────────────────────┘     │                     │
  └──────────────┘  │ │                                         │                     │
                    │ └─────────────────────────────────────────┤ GND                 │
                    ├───────────────────────────────────────────┤ 5V                  │
                    │                                           └─────────────────────┘
                    │               ▲
                    │               │ Nguồn +5V ổn định (Pin 3.7V + mạch Boost 5V)
                    └───────────────┴──► Nối +5V chung cho cả ESP32-S3 và bàn phím
```

> **Lưu ý về diode chống ngược trên ESP32-S3 Super Mini:** Một số bản mạch có diode chặn dòng đi ngược từ chân `5V` ra cổng USB-C. Nếu dùng đầu chuyển OTG mà thấy bàn phím không lên đèn, hãy cấp trực tiếp dây **+5V** từ mạch boost vào cả chân **5V của ESP32-S3** lẫn **dây Đỏ (VBUS) của bàn phím** như sơ đồ trên.
>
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


---

# ESP32-S3 Super Mini — Wired USB Keyboard to Wireless BLE Adapter

This project turns an **ESP32-S3 Super Mini** into a **USB Host → Bluetooth Low Energy (BLE HID Keyboard)** bridge, converting a wired USB keyboard into a wireless Bluetooth keyboard for Windows / macOS with **100% battery level display**, **Caps/Num/Scroll Lock LED sync**, and **Media Keys (Consumer Control)** support.

---

## 1. Wiring Diagram (USB Keyboard ↔ ESP32-S3 Super Mini)

> **Important:** On the **ESP32-S3 Super Mini**, **GPIO 19 (`D-`)** and **GPIO 20 (`D+`)** are **not broken out to the side header pins** — they are wired directly to the onboard **USB-C port**.

Connect your wired USB keyboard to the **USB-C port** of the ESP32-S3 Super Mini using one of these two methods:

- **Option 1 (Recommended — no D+/D- soldering required):** Plug a **USB-C (male) to USB-A (female) OTG adapter** into the ESP32-S3's USB-C port, then plug your keyboard into the USB-A port.
- **Option 2 (Compact internal mod):** Cut the keyboard cable and solder its 4 wires to a **4-pin USB-C male breakout plug (`V`, `G`, `D-`, `D+`)**, then plug it into the ESP32-S3's USB-C port.

| USB Signal | Standard Wire Color | Connection on ESP32-S3 Super Mini | Notes |
| :--- | :--- | :--- | :--- |
| **VBUS (+5V)** | **Red** | **5V pin** (shared +5V power rail) | Supplies +5V to both keyboard & ESP32-S3 |
| **GND** | **Black** | **GND pin** | Common ground |
| **D-** | **White** | **USB-C port D-** *(internal GPIO 19)* | Via OTG adapter or 4-pin USB-C male plug |
| **D+** | **Green** | **USB-C port D+** *(internal GPIO 20)* | Via OTG adapter or 4-pin USB-C male plug |
| *Shield (optional)* | *Braided shield* | *GND (or leave unconnected)* | Cable EMI shielding |

### Wiring Schematic

```text
  [ USB KEYBOARD ]          [ OTG ADAPTER / USB-C PLUG ]        [ ESP32-S3 SUPER MINI ]
  ┌──────────────┐          ┌─────────────────────────────┐     ┌─────────────────────┐
  │ D-   (White) ├──────────┤ D-  (Internal GPIO 19)      ├═════╡ USB-C Port          │
  │ D+   (Green) ├──────────┤ D+  (Internal GPIO 20)      ├═════╡ (USB OTG Host)      │
  │ GND  (Black) ├────┬─────┤ GND                         │     │                     │
  │ VBUS (Red)   ├──┐ │     └─────────────────────────────┘     │                     │
  └──────────────┘  │ │                                         │                     │
                    │ └─────────────────────────────────────────┤ GND                 │
                    ├───────────────────────────────────────────┤ 5V                  │
                    │                                           └─────────────────────┘
                    │               ▲
                    │               │ Regulated +5V Supply (3.7V LiPo + 5V Boost Module)
                    └───────────────┴──► Shared +5V for both ESP32-S3 and USB Keyboard
```

> **Reverse-polarity diode note:** Some ESP32-S3 Super Mini revisions include a blocking diode between the `5V` pin and the USB-C `VBUS` pin. If the keyboard does not power on through an OTG adapter, feed **+5V** directly from your 5V boost module to both the **ESP32-S3 `5V` pin** and the **keyboard's Red (`VBUS`) wire** as shown above.
>
> **Wire color note:** Most USB cables follow **Red (+5V) – White (D-) – Green (D+) – Black (GND)**. If your keyboard uses non-standard colors, verify continuity against the USB-A plug pins (looking into the plug with contacts facing up, left to right: Pin 1 = `5V`, Pin 2 = `D-`, Pin 3 = `D+`, Pin 4 = `GND`).

---

## 2. Power Supply & USB Notes

- **Do not connect the ESP32-S3 USB-C port to a PC data port while the keyboard is connected**, as they share the same physical USB `D+`/`D-` lines.
- **Wireless power options:**
  - Use a 3.7V Li-ion / LiPo battery with a **charging + 5V boost module** (e.g., TP4056 + 5V boost / IP5306, ≥ 500mA output if the keyboard has LEDs), connected to the **`5V`** and **`GND`** pins.
  - Note: The bottom **`B+` / `B-`** pads on the ESP32-S3 Super Mini only power the ESP32-S3 (3.3V) and do not boost voltage to 5V for the USB keyboard.

---

## 3. Arduino IDE Settings

Main sketch: `keyboard_wideless.ino` (compatible with ESP32 Arduino Core 3.x, no external libraries required).

Under **Tools**, configure:
- **Board:** `ESP32S3 Dev Module`
- **USB CDC On Boot:** `Disabled` *(required to avoid conflicts with USB Host)*
- **USB Mode:** `Hardware CDC and JTAG`

### How to Re-flash Later
Because the USB-C port runs in **USB Host** mode during normal operation, to upload new firmware:
1. Unplug the keyboard from the USB-C port.
2. **Hold the `BOOT` button** on the ESP32-S3 Super Mini.
3. Plug the USB-C cable into your PC (or press and release `RST` while holding `BOOT`).
4. Release `BOOT`, select the COM port, and click **Upload**.

---

## 4. Pairing with Your Computer

1. Apply 5V power to the ESP32-S3 (with the USB keyboard connected).
2. On your computer, open **Settings → Bluetooth & devices → Add device → Bluetooth**.
3. Select **`ESP32-S3 Keyboard`** to pair.
4. Once connected, it will show **Connected** with **100% battery**, and typing, **Caps/Num/Scroll Lock LEDs**, and **Media Keys** will work immediately.
