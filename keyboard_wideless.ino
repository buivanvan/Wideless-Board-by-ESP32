#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <HIDTypes.h>

#include "usb/usb_host.h"

#ifndef USB_CLASS_HID
#define USB_CLASS_HID 0x03
#endif

#define DEVICE_NAME "ESP32-S3 Keyboard"
#define BATTERY_LEVEL_PERCENT 100

// ===================== BLE HID =====================
BLEHIDDevice* hid = nullptr;
BLECharacteristic* inputKeyboard = nullptr;
static BLEDescriptorCallbacks defaultDescCallbacks;

volatile bool isConnected = false;
unsigned long lastBatteryNotify = 0;

// Hang doi truyen goi tin 8-byte phim tu USB Host sang BLE
static QueueHandle_t kbdQueue = nullptr;

// Standard HID Keyboard Report Descriptor (Report ID = 1)
static const uint8_t HID_REPORT_DESCRIPTOR[] = {
  USAGE_PAGE(1),      0x01,       // Generic Desktop Controls
  USAGE(1),           0x06,       // Keyboard
  COLLECTION(1),      0x01,       // Application
  REPORT_ID(1),       0x01,       //   Report ID (1)
  USAGE_PAGE(1),      0x07,       //   Keyboard/Keypad
  USAGE_MINIMUM(1),   0xE0,       //   Left Control
  USAGE_MAXIMUM(1),   0xE7,       //   Right GUI
  LOGICAL_MINIMUM(1), 0x00,
  LOGICAL_MAXIMUM(1), 0x01,
  REPORT_SIZE(1),     0x01,       //   1 bit per modifier
  REPORT_COUNT(1),    0x08,       //   8 modifier keys
  HIDINPUT(1),        0x02,       //   Data, Variable, Absolute
  REPORT_COUNT(1),    0x01,       //   1 reserved byte
  REPORT_SIZE(1),     0x08,
  HIDINPUT(1),        0x01,       //   Constant
  REPORT_COUNT(1),    0x06,       //   6 keycodes
  REPORT_SIZE(1),     0x08,
  LOGICAL_MINIMUM(1), 0x00,
  LOGICAL_MAXIMUM(1), 0x65,       //   101 keys
  USAGE_PAGE(1),      0x07,       //   Keyboard/Keypad
  USAGE_MINIMUM(1),   0x00,
  USAGE_MAXIMUM(1),   0x65,
  HIDINPUT(1),        0x00,       //   Data, Array
  END_COLLECTION(0)
};

class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    isConnected = true;
    if (hid != nullptr) {
      hid->setBatteryLevel(BATTERY_LEVEL_PERCENT);
    }
  }

  void onDisconnect(BLEServer* pServer) override {
    isConnected = false;
    BLEDevice::startAdvertising();
  }
};

static void fixDescriptor(BLECharacteristic* chr, uint16_t descUuid, bool fixReadPerm) {
  if (chr == nullptr) return;
  BLEDescriptor* desc = chr->getDescriptorByUUID(BLEUUID(descUuid));
  if (desc != nullptr) {
    desc->setCallbacks(&defaultDescCallbacks);
    if (fixReadPerm) {
      // Fix loi ESP32 Core 3.3.5 (NimBLE): BLEHIDDevice thieu co quyen doc ESP_GATT_PERM_READ
      desc->setAccessPermissions(ESP_GATT_PERM_READ | ESP_GATT_PERM_READ_ENCRYPTED);
    }
  }
}

static void initBLEKeyboard() {
  BLEDevice::init(DEVICE_NAME);

  BLEServer* pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  hid = new BLEHIDDevice(pServer);
  inputKeyboard = hid->inputReport(1);

  uint8_t emptyReport[8] = {0};
  inputKeyboard->setValue(emptyReport, sizeof(emptyReport));

  fixDescriptor(inputKeyboard, 0x2908, true);
  fixDescriptor(hid->batteryService()->getCharacteristic(BLEUUID((uint16_t)0x2a19)), 0x2904, false);

  hid->manufacturer()->setValue("ESP32-S3");
  hid->pnp(0x02, 0xe502, 0xa111, 0x0210);
  hid->hidInfo(0x00, 0x01);

  BLESecurity* pSecurity = new BLESecurity();
  pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);
  pSecurity->setCapability(ESP_IO_CAP_NONE);
  pSecurity->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
  pSecurity->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);

  hid->reportMap((uint8_t*)HID_REPORT_DESCRIPTOR, sizeof(HID_REPORT_DESCRIPTOR));
  hid->startServices();

  hid->setBatteryLevel(BATTERY_LEVEL_PERCENT);

  BLEAdvertising* pAdvertising = pServer->getAdvertising();
  pAdvertising->setAppearance(HID_KEYBOARD);
  pAdvertising->addServiceUUID(hid->hidService()->getUUID());
  pAdvertising->addServiceUUID(hid->batteryService()->getUUID());
  pAdvertising->setScanResponse(true);
  pAdvertising->start();
}

// ===================== USB HOST HID KEYBOARD =====================
static usb_host_client_handle_t usb_client_hdl = nullptr;
static usb_device_handle_t kbd_dev_hdl = nullptr;
static uint8_t kbd_intf_num = 0;
static uint8_t kbd_ep_addr = 0;
static uint16_t kbd_ep_mps = 8;
static usb_transfer_t* kbd_in_xfer = nullptr;
static uint8_t last_usb_report[8] = {0};

static void kbd_in_transfer_cb(usb_transfer_t* transfer) {
  if (kbd_dev_hdl == nullptr) {
    return;
  }

  if (transfer->status == USB_TRANSFER_STATUS_COMPLETED) {
    if (transfer->actual_num_bytes >= 8) {
      if (memcmp(last_usb_report, transfer->data_buffer, 8) != 0) {
        memcpy(last_usb_report, transfer->data_buffer, 8);
        if (kbdQueue != nullptr) {
          xQueueSend(kbdQueue, last_usb_report, 0);
        }
      }
    }
    // Tiep tuc lang nghe phim moi
    usb_host_transfer_submit(transfer);
  } else if (transfer->status == USB_TRANSFER_STATUS_TIMED_OUT ||
             transfer->status == USB_TRANSFER_STATUS_STALL) {
    usb_host_transfer_submit(transfer);
  }
}

static void start_kbd_polling() {
  if (kbd_dev_hdl == nullptr || kbd_ep_addr == 0) return;

  if (kbd_in_xfer == nullptr) {
    if (usb_host_transfer_alloc(kbd_ep_mps, 0, &kbd_in_xfer) != ESP_OK) {
      return;
    }
  }

  kbd_in_xfer->device_handle = kbd_dev_hdl;
  kbd_in_xfer->bEndpointAddress = kbd_ep_addr;
  kbd_in_xfer->num_bytes = kbd_ep_mps;
  kbd_in_xfer->callback = kbd_in_transfer_cb;
  kbd_in_xfer->context = nullptr;

  usb_host_transfer_submit(kbd_in_xfer);
}

static void ctrl_transfer_cb(usb_transfer_t* transfer) {
  usb_host_transfer_free(transfer);
  // Sau khi gui SET_PROTOCOL (Boot Protocol), bat dau doc phim tu Interrupt IN endpoint
  start_kbd_polling();
}

static void send_set_boot_protocol(usb_device_handle_t dev_hdl, uint8_t intf_num) {
  usb_transfer_t* ctrl_xfer = nullptr;
  if (usb_host_transfer_alloc(sizeof(usb_setup_packet_t), 0, &ctrl_xfer) != ESP_OK) {
    start_kbd_polling();
    return;
  }

  usb_setup_packet_t* setup = (usb_setup_packet_t*)ctrl_xfer->data_buffer;
  setup->bmRequestType = 0x21;  // Host-to-Device | Class | Interface
  setup->bRequest = 0x0B;       // HID SET_PROTOCOL
  setup->wValue = 0x0000;       // 0 = Boot Protocol (chuan 8 byte: modifier + reserved + 6 keys)
  setup->wIndex = intf_num;
  setup->wLength = 0;

  ctrl_xfer->device_handle = dev_hdl;
  ctrl_xfer->bEndpointAddress = 0;
  ctrl_xfer->num_bytes = sizeof(usb_setup_packet_t);
  ctrl_xfer->callback = ctrl_transfer_cb;
  ctrl_xfer->context = nullptr;

  if (usb_host_transfer_submit_control(usb_client_hdl, ctrl_xfer) != ESP_OK) {
    usb_host_transfer_free(ctrl_xfer);
    start_kbd_polling();
  }
}

static void usb_client_event_cb(const usb_host_client_event_msg_t* event_msg, void* arg) {
  if (event_msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
    if (kbd_dev_hdl != nullptr) {
      return;  // Da co ban phim dang ket noi
    }

    usb_device_handle_t dev_hdl = nullptr;
    if (usb_host_device_open(usb_client_hdl, event_msg->new_dev.address, &dev_hdl) != ESP_OK) {
      return;
    }

    const usb_config_desc_t* config_desc = nullptr;
    if (usb_host_get_active_config_descriptor(dev_hdl, &config_desc) != ESP_OK) {
      usb_host_device_close(usb_client_hdl, dev_hdl);
      return;
    }

    // Quet cac interface de tim HID Keyboard (Class 0x03, Protocol 0x01)
    int offset = 0;
    const usb_standard_desc_t* cur_desc = (const usb_standard_desc_t*)config_desc;
    bool found_kbd = false;
    bool in_kbd_intf = false;
    uint8_t alt_setting = 0;

    while (cur_desc != nullptr) {
      if (cur_desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
        const usb_intf_desc_t* intf = (const usb_intf_desc_t*)cur_desc;
        if (intf->bInterfaceClass == USB_CLASS_HID && intf->bInterfaceProtocol == 1) {
          in_kbd_intf = true;
          kbd_intf_num = intf->bInterfaceNumber;
          alt_setting = intf->bAlternateSetting;
        } else {
          in_kbd_intf = false;
        }
      } else if (cur_desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT && in_kbd_intf) {
        const usb_ep_desc_t* ep = (const usb_ep_desc_t*)cur_desc;
        bool is_in = (ep->bEndpointAddress & 0x80) != 0;
        bool is_int = (ep->bmAttributes & USB_BM_ATTRIBUTES_XFERTYPE_MASK) == USB_BM_ATTRIBUTES_XFER_INT;
        if (is_in && is_int) {
          kbd_ep_addr = ep->bEndpointAddress;
          kbd_ep_mps = ep->wMaxPacketSize;
          found_kbd = true;
          break;
        }
      }
      cur_desc = usb_parse_next_descriptor(cur_desc, config_desc->wTotalLength, &offset);
    }

    if (found_kbd) {
      if (usb_host_interface_claim(usb_client_hdl, dev_hdl, kbd_intf_num, alt_setting) == ESP_OK) {
        kbd_dev_hdl = dev_hdl;
        memset(last_usb_report, 0, sizeof(last_usb_report));
        send_set_boot_protocol(dev_hdl, kbd_intf_num);
      } else {
        usb_host_device_close(usb_client_hdl, dev_hdl);
      }
    } else {
      usb_host_device_close(usb_client_hdl, dev_hdl);
    }

  } else if (event_msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    if (event_msg->dev_gone.dev_hdl == kbd_dev_hdl && kbd_dev_hdl != nullptr) {
      usb_device_handle_t gone_dev = kbd_dev_hdl;
      kbd_dev_hdl = nullptr;

      // Gui goi nha tat ca phim de khong bi ket phim khi rut ban phim USB
      memset(last_usb_report, 0, sizeof(last_usb_report));
      if (kbdQueue != nullptr) {
        xQueueSend(kbdQueue, last_usb_report, 0);
      }

      if (kbd_ep_addr != 0) {
        usb_host_endpoint_halt(gone_dev, kbd_ep_addr);
        usb_host_endpoint_flush(gone_dev, kbd_ep_addr);
      }
      usb_host_interface_release(usb_client_hdl, gone_dev, kbd_intf_num);
      usb_host_device_close(usb_client_hdl, gone_dev);

      if (kbd_in_xfer != nullptr) {
        usb_host_transfer_free(kbd_in_xfer);
        kbd_in_xfer = nullptr;
      }
      kbd_ep_addr = 0;
    }
  }
}

static void usb_host_lib_task(void* arg) {
  while (true) {
    uint32_t event_flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
  }
}

static void usb_host_client_task(void* arg) {
  usb_host_client_config_t client_config = {};
  client_config.is_synchronous = false;
  client_config.max_num_event_msg = 5;
  client_config.async.client_event_callback = usb_client_event_cb;
  client_config.async.callback_arg = nullptr;

  if (usb_host_client_register(&client_config, &usb_client_hdl) != ESP_OK) {
    vTaskDelete(nullptr);
    return;
  }

  while (true) {
    usb_host_client_handle_events(usb_client_hdl, portMAX_DELAY);
  }
}

static void initUSBHost() {
  usb_host_config_t host_config = {};
  host_config.skip_phy_setup = false;
  host_config.intr_flags = ESP_INTR_FLAG_LEVEL1;

  if (usb_host_install(&host_config) == ESP_OK) {
    xTaskCreatePinnedToCore(usb_host_lib_task, "usb_lib", 4096, nullptr, 2, nullptr, 0);
    xTaskCreatePinnedToCore(usb_host_client_task, "usb_cli", 4096, nullptr, 2, nullptr, 0);
  }
}

// ===================== SETUP & LOOP =====================
void setup() {
  kbdQueue = xQueueCreate(16, 8);

  // Khoi dong BLE HID Keyboard truoc
  initBLEKeyboard();

  // Khoi dong USB OTG Host (GPIO 19 = D-, GPIO 20 = D+) de doc ban phim co day
  initUSBHost();
}

void loop() {
  uint8_t report[8];

  // Cho toi da 10ms de nhan goi phim tu USB Host (phan hoi tuc thi khi bam phim)
  if (xQueueReceive(kbdQueue, report, pdMS_TO_TICKS(10)) == pdTRUE) {
    if (isConnected && inputKeyboard != nullptr) {
      inputKeyboard->setValue(report, sizeof(report));
      inputKeyboard->notify();
    }
  }

  // Cap nhat muc pin 100% dinh ky moi 5 giay khi dang ket noi
  if (isConnected && (millis() - lastBatteryNotify >= 5000)) {
    lastBatteryNotify = millis();
    hid->setBatteryLevel(BATTERY_LEVEL_PERCENT);
  }
}
