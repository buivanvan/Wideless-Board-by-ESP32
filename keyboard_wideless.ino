#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <BLE2904.h>
#include <BLEHIDDevice.h>
#include <BLESecurity.h>
#include <HIDTypes.h>

#include <host/ble_hs.h>
#include <host/ble_gatt.h>
#include <host/ble_uuid.h>

#include "usb/usb_host.h"

#ifndef USB_CLASS_HID
#define USB_CLASS_HID 0x03
#endif

#define DEVICE_NAME "ESP32-S3 Keyboard"
#define BATTERY_LEVEL_PERCENT 100

// ===================== QUEUES =====================
static QueueHandle_t kbdQueue = nullptr;    // 8-byte keyboard reports (USB -> BLE)
static QueueHandle_t mediaQueue = nullptr;  // 2-byte media key usage (USB -> BLE)
static QueueHandle_t ledQueue = nullptr;    // 1-byte LED state (BLE -> USB)

// ===================== BLE STATE =====================
static BLECharacteristic* batteryLevelChar = nullptr;
static BLEDescriptorCallbacks defaultDescCallbacks;

volatile bool isConnected = false;
volatile uint16_t bleConnHandle = BLE_HS_CONN_HANDLE_NONE;
unsigned long lastBatteryNotify = 0;

static uint16_t hidKbdInputHandle = 0;
static uint16_t hidKbdOutputHandle = 0;
static uint16_t hidMediaInputHandle = 0;

static uint8_t bleKbdReport[8] = {0};
static uint8_t bleMediaReport[2] = {0};
static uint8_t bleLedState = 0;
static uint8_t hidProtocolMode = 0x01;  // 1 = Report Protocol
static const uint8_t hidInfoValue[4] = {0x11, 0x01, 0x00, 0x01};  // HID v1.11, RemoteWake

// HID Report Descriptor:
// - Report ID 1: Standard Keyboard (8-byte Input + 1-byte LED Output)
// - Report ID 2: Consumer Control / Media Keys (16-bit Usage Input)
static const uint8_t HID_REPORT_DESCRIPTOR[] = {
  // ---- Report ID 1: Keyboard + LEDs ----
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
  REPORT_COUNT(1),    0x05,       //   5 LEDs (Num, Caps, Scroll, Compose, Kana)
  REPORT_SIZE(1),     0x01,
  USAGE_PAGE(1),      0x08,       //   LEDs
  USAGE_MINIMUM(1),   0x01,
  USAGE_MAXIMUM(1),   0x05,
  HIDOUTPUT(1),       0x02,       //   Data, Variable, Absolute
  REPORT_COUNT(1),    0x01,       //   3-bit padding
  REPORT_SIZE(1),     0x03,
  HIDOUTPUT(1),       0x01,       //   Constant
  REPORT_COUNT(1),    0x06,       //   6 keycodes
  REPORT_SIZE(1),     0x08,
  LOGICAL_MINIMUM(1), 0x00,
  LOGICAL_MAXIMUM(1), 0x65,       //   101 keys
  USAGE_PAGE(1),      0x07,       //   Keyboard/Keypad
  USAGE_MINIMUM(1),   0x00,
  USAGE_MAXIMUM(1),   0x65,
  HIDINPUT(1),        0x00,       //   Data, Array
  END_COLLECTION(0),

  // ---- Report ID 2: Consumer Control (Media Keys) ----
  USAGE_PAGE(1),      0x0C,       // Consumer
  USAGE(1),           0x01,       // Consumer Control
  COLLECTION(1),      0x01,       // Application
  REPORT_ID(1),       0x02,       //   Report ID (2)
  LOGICAL_MINIMUM(1), 0x00,
  LOGICAL_MAXIMUM(2), 0xFF, 0x03, //   0x0000 .. 0x03FF (Vol+/-, Mute, Play/Pause, Next/Prev...)
  USAGE_MINIMUM(1),   0x00,
  USAGE_MAXIMUM(2),   0xFF, 0x03,
  REPORT_SIZE(1),     0x10,       //   16 bits
  REPORT_COUNT(1),    0x01,       //   1 usage at a time
  HIDINPUT(1),        0x00,       //   Data, Array
  END_COLLECTION(0)
};

// ===================== NATIVE NIMBLE HID GATT SERVICE (0x1812) =====================
// Dang ky truc tiep bang NimBLE C API de ho tro dong thoi nhieu characteristic 0x2A4D
// (Keyboard Input, LED Output, Media Keys Input) - tranh loi trung UUID cua BLEService 3.3.5
static const ble_uuid16_t uuid_hid_svc    = BLE_UUID16_INIT(0x1812);
static const ble_uuid16_t uuid_hid_info   = BLE_UUID16_INIT(0x2A4A);
static const ble_uuid16_t uuid_report_map = BLE_UUID16_INIT(0x2A4B);
static const ble_uuid16_t uuid_hid_ctrl   = BLE_UUID16_INIT(0x2A4C);
static const ble_uuid16_t uuid_report     = BLE_UUID16_INIT(0x2A4D);
static const ble_uuid16_t uuid_proto_mode = BLE_UUID16_INIT(0x2A4E);
static const ble_uuid16_t uuid_report_ref = BLE_UUID16_INIT(0x2908);

static const uint8_t ref_kbd_input[2]   = {0x01, 0x01};  // Report ID 1, Input
static const uint8_t ref_kbd_output[2]  = {0x01, 0x02};  // Report ID 1, Output (LEDs)
static const uint8_t ref_media_input[2] = {0x02, 0x01};  // Report ID 2, Input (Media)

static int gatt_hid_info_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  int rc = os_mbuf_append(ctxt->om, hidInfoValue, sizeof(hidInfoValue));
  return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int gatt_report_map_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  int rc = os_mbuf_append(ctxt->om, HID_REPORT_DESCRIPTOR, sizeof(HID_REPORT_DESCRIPTOR));
  return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int gatt_hid_ctrl_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  return 0;  // Suspend / Exit Suspend
}

static int gatt_proto_mode_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
    int rc = os_mbuf_append(ctxt->om, &hidProtocolMode, 1);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
  } else if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
    if (OS_MBUF_PKTLEN(ctxt->om) >= 1) {
      os_mbuf_copydata(ctxt->om, 0, 1, &hidProtocolMode);
    }
    return 0;
  }
  return BLE_ATT_ERR_UNLIKELY;
}

static int gatt_report_ref_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  const uint8_t* ref = (const uint8_t*)arg;
  int rc = os_mbuf_append(ctxt->om, ref, 2);
  return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int gatt_kbd_input_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  int rc = os_mbuf_append(ctxt->om, bleKbdReport, sizeof(bleKbdReport));
  return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int gatt_kbd_output_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
    int rc = os_mbuf_append(ctxt->om, &bleLedState, 1);
    return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
  } else if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
    if (OS_MBUF_PKTLEN(ctxt->om) >= 1) {
      uint8_t newLed = 0;
      os_mbuf_copydata(ctxt->om, 0, 1, &newLed);
      bleLedState = newLed;
      if (ledQueue != nullptr) {
        xQueueOverwrite(ledQueue, &newLed);
      }
    }
    return 0;
  }
  return BLE_ATT_ERR_UNLIKELY;
}

static int gatt_media_input_cb(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt* ctxt, void* arg) {
  int rc = os_mbuf_append(ctxt->om, bleMediaReport, sizeof(bleMediaReport));
  return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static struct ble_gatt_dsc_def dsc_kbd_input[] = {
  {
    .uuid = &uuid_report_ref.u,
    .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
    .min_key_size = 0,
    .access_cb = gatt_report_ref_cb,
    .arg = (void*)ref_kbd_input,
  },
  {0}
};

static struct ble_gatt_dsc_def dsc_kbd_output[] = {
  {
    .uuid = &uuid_report_ref.u,
    .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
    .min_key_size = 0,
    .access_cb = gatt_report_ref_cb,
    .arg = (void*)ref_kbd_output,
  },
  {0}
};

static struct ble_gatt_dsc_def dsc_media_input[] = {
  {
    .uuid = &uuid_report_ref.u,
    .att_flags = BLE_ATT_F_READ | BLE_ATT_F_READ_ENC,
    .min_key_size = 0,
    .access_cb = gatt_report_ref_cb,
    .arg = (void*)ref_media_input,
  },
  {0}
};

static struct ble_gatt_chr_def hid_characteristics[] = {
  {
    .uuid = &uuid_hid_info.u,
    .access_cb = gatt_hid_info_cb,
    .arg = nullptr,
    .descriptors = nullptr,
    .flags = BLE_GATT_CHR_F_READ,
    .min_key_size = 0,
    .val_handle = nullptr,
  },
  {
    .uuid = &uuid_report_map.u,
    .access_cb = gatt_report_map_cb,
    .arg = nullptr,
    .descriptors = nullptr,
    .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC,
    .min_key_size = 0,
    .val_handle = nullptr,
  },
  {
    .uuid = &uuid_hid_ctrl.u,
    .access_cb = gatt_hid_ctrl_cb,
    .arg = nullptr,
    .descriptors = nullptr,
    .flags = BLE_GATT_CHR_F_WRITE_NO_RSP,
    .min_key_size = 0,
    .val_handle = nullptr,
  },
  {
    .uuid = &uuid_proto_mode.u,
    .access_cb = gatt_proto_mode_cb,
    .arg = nullptr,
    .descriptors = nullptr,
    .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE_NO_RSP,
    .min_key_size = 0,
    .val_handle = nullptr,
  },
  {
    // Report ID 1: Keyboard Input (8 bytes)
    .uuid = &uuid_report.u,
    .access_cb = gatt_kbd_input_cb,
    .arg = nullptr,
    .descriptors = dsc_kbd_input,
    .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY,
    .min_key_size = 0,
    .val_handle = &hidKbdInputHandle,
  },
  {
    // Report ID 1: Keyboard Output / LEDs (1 byte)
    .uuid = &uuid_report.u,
    .access_cb = gatt_kbd_output_cb,
    .arg = nullptr,
    .descriptors = dsc_kbd_output,
    .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC,
    .min_key_size = 0,
    .val_handle = &hidKbdOutputHandle,
  },
  {
    // Report ID 2: Consumer Control / Media Keys (2 bytes)
    .uuid = &uuid_report.u,
    .access_cb = gatt_media_input_cb,
    .arg = nullptr,
    .descriptors = dsc_media_input,
    .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_NOTIFY,
    .min_key_size = 0,
    .val_handle = &hidMediaInputHandle,
  },
  {0}
};

static const struct ble_gatt_svc_def hid_gatt_svcs[] = {
  {
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = &uuid_hid_svc.u,
    .includes = nullptr,
    .characteristics = hid_characteristics,
  },
  {0}
};

static void sendBleNotification(uint16_t valHandle, const uint8_t* data, size_t len) {
  if (!isConnected || bleConnHandle == BLE_HS_CONN_HANDLE_NONE || valHandle == 0) {
    return;
  }
  struct os_mbuf* om = ble_hs_mbuf_from_flat(data, len);
  if (om != nullptr) {
    ble_gatts_notify_custom(bleConnHandle, valHandle, om);
  }
}

static void updateBatteryLevel(uint8_t level) {
  if (batteryLevelChar != nullptr) {
    batteryLevelChar->setValue(&level, 1);
    if (isConnected) {
      batteryLevelChar->notify();
    }
  }
}

class MyServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    isConnected = true;
    bleConnHandle = pServer->getConnId();
    updateBatteryLevel(BATTERY_LEVEL_PERCENT);
  }

  void onDisconnect(BLEServer* pServer) override {
    isConnected = false;
    bleConnHandle = BLE_HS_CONN_HANDLE_NONE;
    BLEDevice::startAdvertising();
  }
};

static void initBLEKeyboard() {
  BLEDevice::init(DEVICE_NAME);

  BLEServer* pServer = BLEDevice::createServer();
  pServer->setCallbacks(new MyServerCallbacks());

  // 1) Device Information Service (0x180A)
  BLEService* devInfoSvc = pServer->createService(BLEUUID((uint16_t)0x180A));
  BLECharacteristic* mfgChar = devInfoSvc->createCharacteristic(BLEUUID((uint16_t)0x2A29), BLECharacteristic::PROPERTY_READ);
  mfgChar->setValue("ESP32-S3");
  BLECharacteristic* pnpChar = devInfoSvc->createCharacteristic(BLEUUID((uint16_t)0x2A50), BLECharacteristic::PROPERTY_READ);
  uint8_t pnpVal[] = {0x02, 0xE5, 0x02, 0xA1, 0x11, 0x02, 0x10};
  pnpChar->setValue(pnpVal, sizeof(pnpVal));
  devInfoSvc->start();

  // 2) Battery Service (0x180F)
  BLEService* batSvc = pServer->createService(BLEUUID((uint16_t)0x180F));
  batteryLevelChar = batSvc->createCharacteristic(
    BLEUUID((uint16_t)0x2A19),
    BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY
  );
  BLE2904* batDesc = new BLE2904();
  batDesc->setFormat(BLE2904::FORMAT_UINT8);
  batDesc->setNamespace(1);
  batDesc->setUnit(0x27AD);
  batDesc->setCallbacks(&defaultDescCallbacks);  // Fix bug nullptr descriptor callback 3.3.5
  batteryLevelChar->addDescriptor(batDesc);
  batSvc->start();
  updateBatteryLevel(BATTERY_LEVEL_PERCENT);

  // 3) Native NimBLE HID Service (0x1812) voi du 3 Report: Keyboard + LED + Media Keys
  ble_gatts_count_cfg(hid_gatt_svcs);
  ble_gatts_add_svcs(hid_gatt_svcs);

  // 4) BLE Security (Just Works + Bonding)
  BLESecurity* pSecurity = new BLESecurity();
  pSecurity->setAuthenticationMode(ESP_LE_AUTH_BOND);
  pSecurity->setCapability(ESP_IO_CAP_NONE);
  pSecurity->setInitEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);
  pSecurity->setRespEncryptionKey(ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK);

  // 5) Advertising
  BLEAdvertising* pAdvertising = pServer->getAdvertising();
  pAdvertising->setAppearance(HID_KEYBOARD);
  pAdvertising->addServiceUUID(BLEUUID((uint16_t)0x1812));
  pAdvertising->addServiceUUID(BLEUUID((uint16_t)0x180F));
  pAdvertising->setScanResponse(true);
  pAdvertising->start();
}

// ===================== USB HOST (KEYBOARD + MEDIA + LED) =====================
static usb_host_client_handle_t usb_client_hdl = nullptr;
static usb_device_handle_t kbd_dev_hdl = nullptr;

// Keyboard interface
static uint8_t kbd_intf_num = 0;
static uint8_t kbd_ep_addr = 0;
static uint16_t kbd_ep_mps = 8;
static usb_transfer_t* kbd_in_xfer = nullptr;
static uint8_t last_usb_report[8] = {0};

// Media / Consumer Control interface (optional)
static bool has_media_intf = false;
static uint8_t media_intf_num = 0;
static uint8_t media_ep_addr = 0;
static uint16_t media_ep_mps = 8;
static usb_transfer_t* media_in_xfer = nullptr;
static uint16_t last_media_usage = 0;

static void led_ctrl_transfer_cb(usb_transfer_t* transfer) {
  usb_host_transfer_free(transfer);
}

static void send_usb_led_report(uint8_t led_mask) {
  if (kbd_dev_hdl == nullptr || usb_client_hdl == nullptr) {
    return;
  }

  const size_t total_len = sizeof(usb_setup_packet_t) + 1;
  usb_transfer_t* ctrl_xfer = nullptr;
  if (usb_host_transfer_alloc(total_len, 0, &ctrl_xfer) != ESP_OK) {
    return;
  }

  usb_setup_packet_t* setup = (usb_setup_packet_t*)ctrl_xfer->data_buffer;
  setup->bmRequestType = 0x21;  // Host-to-Device | Class | Interface
  setup->bRequest = 0x09;       // HID SET_REPORT
  setup->wValue = 0x0200;       // 0x02 = Output Report, 0x00 = Report ID 0 (Boot)
  setup->wIndex = kbd_intf_num;
  setup->wLength = 1;
  ctrl_xfer->data_buffer[sizeof(usb_setup_packet_t)] = led_mask;

  ctrl_xfer->device_handle = kbd_dev_hdl;
  ctrl_xfer->bEndpointAddress = 0;
  ctrl_xfer->num_bytes = total_len;
  ctrl_xfer->callback = led_ctrl_transfer_cb;
  ctrl_xfer->context = nullptr;

  if (usb_host_transfer_submit_control(usb_client_hdl, ctrl_xfer) != ESP_OK) {
    usb_host_transfer_free(ctrl_xfer);
  }
}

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
    usb_host_transfer_submit(transfer);
  } else if (transfer->status == USB_TRANSFER_STATUS_TIMED_OUT ||
             transfer->status == USB_TRANSFER_STATUS_STALL) {
    usb_host_transfer_submit(transfer);
  }
}

static void media_in_transfer_cb(usb_transfer_t* transfer) {
  if (kbd_dev_hdl == nullptr || !has_media_intf) {
    return;
  }

  if (transfer->status == USB_TRANSFER_STATUS_COMPLETED) {
    if (transfer->actual_num_bytes >= 2) {
      const uint8_t* buf = transfer->data_buffer;
      uint16_t usage = 0;
      if (transfer->actual_num_bytes == 2) {
        usage = (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
      } else {
        // Da so ban phim gui [ReportID, usage_lo, usage_hi, ...]
        usage = (uint16_t)buf[1] | ((uint16_t)buf[2] << 8);
      }

      // Chi forward cac ma Consumer Control hop le (0x0000 = nha phim, 0x0001..0x03FF = phim media)
      if (usage <= 0x03FF && usage != last_media_usage) {
        last_media_usage = usage;
        uint8_t rep[2] = {(uint8_t)(usage & 0xFF), (uint8_t)(usage >> 8)};
        if (mediaQueue != nullptr) {
          xQueueSend(mediaQueue, rep, 0);
        }
      }
    }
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

static void start_media_polling() {
  if (kbd_dev_hdl == nullptr || !has_media_intf || media_ep_addr == 0) return;

  if (media_in_xfer == nullptr) {
    if (usb_host_transfer_alloc(media_ep_mps, 0, &media_in_xfer) != ESP_OK) {
      return;
    }
  }

  media_in_xfer->device_handle = kbd_dev_hdl;
  media_in_xfer->bEndpointAddress = media_ep_addr;
  media_in_xfer->num_bytes = media_ep_mps;
  media_in_xfer->callback = media_in_transfer_cb;
  media_in_xfer->context = nullptr;

  usb_host_transfer_submit(media_in_xfer);
}

static void ctrl_set_protocol_cb(usb_transfer_t* transfer) {
  usb_host_transfer_free(transfer);
  start_kbd_polling();
  start_media_polling();
  // Dong bo trang thai LED hien tai (Caps/Num/Scroll Lock) ngay khi cam ban phim
  send_usb_led_report(bleLedState);
}

static void send_set_boot_protocol(usb_device_handle_t dev_hdl, uint8_t intf_num) {
  usb_transfer_t* ctrl_xfer = nullptr;
  if (usb_host_transfer_alloc(sizeof(usb_setup_packet_t), 0, &ctrl_xfer) != ESP_OK) {
    start_kbd_polling();
    start_media_polling();
    return;
  }

  usb_setup_packet_t* setup = (usb_setup_packet_t*)ctrl_xfer->data_buffer;
  setup->bmRequestType = 0x21;  // Host-to-Device | Class | Interface
  setup->bRequest = 0x0B;       // HID SET_PROTOCOL
  setup->wValue = 0x0000;       // 0 = Boot Protocol
  setup->wIndex = intf_num;
  setup->wLength = 0;

  ctrl_xfer->device_handle = dev_hdl;
  ctrl_xfer->bEndpointAddress = 0;
  ctrl_xfer->num_bytes = sizeof(usb_setup_packet_t);
  ctrl_xfer->callback = ctrl_set_protocol_cb;
  ctrl_xfer->context = nullptr;

  if (usb_host_transfer_submit_control(usb_client_hdl, ctrl_xfer) != ESP_OK) {
    usb_host_transfer_free(ctrl_xfer);
    start_kbd_polling();
    start_media_polling();
  }
}

static void usb_client_event_cb(const usb_host_client_event_msg_t* event_msg, void* arg) {
  if (event_msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
    if (kbd_dev_hdl != nullptr) {
      return;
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

    int offset = 0;
    const usb_standard_desc_t* cur_desc = (const usb_standard_desc_t*)config_desc;
    bool found_kbd = false;
    bool found_media = false;
    int cur_intf_type = 0;  // 0 = none, 1 = kbd, 2 = media
    uint8_t kbd_alt = 0;
    uint8_t media_alt = 0;

    while (cur_desc != nullptr) {
      if (cur_desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
        const usb_intf_desc_t* intf = (const usb_intf_desc_t*)cur_desc;
        if (intf->bInterfaceClass == USB_CLASS_HID && intf->bInterfaceProtocol == 1 && !found_kbd) {
          cur_intf_type = 1;
          kbd_intf_num = intf->bInterfaceNumber;
          kbd_alt = intf->bAlternateSetting;
        } else if (intf->bInterfaceClass == USB_CLASS_HID && intf->bInterfaceProtocol == 0 && !found_media) {
          cur_intf_type = 2;
          media_intf_num = intf->bInterfaceNumber;
          media_alt = intf->bAlternateSetting;
        } else {
          cur_intf_type = 0;
        }
      } else if (cur_desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT && cur_intf_type != 0) {
        const usb_ep_desc_t* ep = (const usb_ep_desc_t*)cur_desc;
        bool is_in = (ep->bEndpointAddress & 0x80) != 0;
        bool is_int = (ep->bmAttributes & USB_BM_ATTRIBUTES_XFERTYPE_MASK) == USB_BM_ATTRIBUTES_XFER_INT;
        if (is_in && is_int) {
          if (cur_intf_type == 1 && !found_kbd) {
            kbd_ep_addr = ep->bEndpointAddress;
            kbd_ep_mps = ep->wMaxPacketSize;
            found_kbd = true;
            cur_intf_type = 0;
          } else if (cur_intf_type == 2 && !found_media) {
            media_ep_addr = ep->bEndpointAddress;
            media_ep_mps = ep->wMaxPacketSize;
            found_media = true;
            cur_intf_type = 0;
          }
        }
      }
      cur_desc = usb_parse_next_descriptor(cur_desc, config_desc->wTotalLength, &offset);
    }

    if (found_kbd) {
      if (usb_host_interface_claim(usb_client_hdl, dev_hdl, kbd_intf_num, kbd_alt) == ESP_OK) {
        kbd_dev_hdl = dev_hdl;
        memset(last_usb_report, 0, sizeof(last_usb_report));

        has_media_intf = false;
        if (found_media) {
          if (usb_host_interface_claim(usb_client_hdl, dev_hdl, media_intf_num, media_alt) == ESP_OK) {
            has_media_intf = true;
            last_media_usage = 0;
          }
        }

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

      // Nha tat ca phim thuong va phim media de khong bi ket phim
      memset(last_usb_report, 0, sizeof(last_usb_report));
      if (kbdQueue != nullptr) {
        xQueueSend(kbdQueue, last_usb_report, 0);
      }
      if (last_media_usage != 0) {
        last_media_usage = 0;
        uint8_t zeroMedia[2] = {0, 0};
        if (mediaQueue != nullptr) {
          xQueueSend(mediaQueue, zeroMedia, 0);
        }
      }

      if (kbd_ep_addr != 0) {
        usb_host_endpoint_halt(gone_dev, kbd_ep_addr);
        usb_host_endpoint_flush(gone_dev, kbd_ep_addr);
      }
      usb_host_interface_release(usb_client_hdl, gone_dev, kbd_intf_num);

      if (has_media_intf) {
        if (media_ep_addr != 0) {
          usb_host_endpoint_halt(gone_dev, media_ep_addr);
          usb_host_endpoint_flush(gone_dev, media_ep_addr);
        }
        usb_host_interface_release(usb_client_hdl, gone_dev, media_intf_num);
        has_media_intf = false;
      }

      usb_host_device_close(usb_client_hdl, gone_dev);

      if (kbd_in_xfer != nullptr) {
        usb_host_transfer_free(kbd_in_xfer);
        kbd_in_xfer = nullptr;
      }
      if (media_in_xfer != nullptr) {
        usb_host_transfer_free(media_in_xfer);
        media_in_xfer = nullptr;
      }
      kbd_ep_addr = 0;
      media_ep_addr = 0;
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
  mediaQueue = xQueueCreate(8, 2);
  ledQueue = xQueueCreate(1, 1);

  initBLEKeyboard();
  initUSBHost();
}

void loop() {
  uint8_t kbdRep[8];
  uint8_t mediaRep[2];
  uint8_t ledMask = 0;

  // 1) Gui phim thuong tu USB -> BLE
  if (xQueueReceive(kbdQueue, kbdRep, pdMS_TO_TICKS(5)) == pdTRUE) {
    memcpy(bleKbdReport, kbdRep, sizeof(bleKbdReport));
    sendBleNotification(hidKbdInputHandle, bleKbdReport, sizeof(bleKbdReport));
  }

  // 2) Gui phim Media (Vol+/-, Mute, Play/Pause, Next/Prev...) tu USB -> BLE
  while (xQueueReceive(mediaQueue, mediaRep, 0) == pdTRUE) {
    memcpy(bleMediaReport, mediaRep, sizeof(bleMediaReport));
    sendBleNotification(hidMediaInputHandle, bleMediaReport, sizeof(bleMediaReport));
  }

  // 3) Dong bo den LED (Caps Lock / Num Lock / Scroll Lock) tu Windows BLE -> ban phim USB
  if (xQueueReceive(ledQueue, &ledMask, 0) == pdTRUE) {
    send_usb_led_report(ledMask);
  }

  // 4) Cap nhat muc pin 100% dinh ky moi 5 giay
  if (isConnected && (millis() - lastBatteryNotify >= 5000)) {
    lastBatteryNotify = millis();
    updateBatteryLevel(BATTERY_LEVEL_PERCENT);
  }
}
