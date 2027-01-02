#define I2C_SCL 1
#define I2C_SDA 2
#define PIN_VBAT_READ    8
#define AREF_VOLTAGE            (3.0)
#define ADC_MULTIPLIER (2.11F)
#define PIN_BUZZER 9
#define PIN_VEXT_EN_ACTIVE HIGH
#define PIN_VEXT_EN 46
#define PIN_USER_BTN 21
//#define PIN_LED 3
//#define PIN_STATUS_LED 1
#define PIN_PWRBTN 14

#define PIN_DISPLAY_MISO               (-1)
#define PIN_DISPLAY_MOSI               (45)
#define PIN_DISPLAY_SCLK               (38)
#define PIN_DISPLAY_CS                 (39)
#define PIN_DISPLAY_DC                 (40)
#define PIN_DISPLAY_RST                (41)
#define PIN_DISPLAY_BUSY               (42)
#define EXP_PIN_BACKLIGHT              (5)
#define EXP_PIN_POWER                  (4)

#define PIN_GPS_EN                      (11)
#define PIN_GPS_RESET                   (13)
#define PIN_GPS_RX                      (20)
#define PIN_GPS_TX                      (19)
#define PIN_GPS_SWITCH                  (10)
#define GPS_SWITCH_IS_HARDWARE          (1)

// ThinkNode M5 hardware revisions (no external labeling):
// v1.0: Quectel L76K, GPS switch GPIO10, UART TX 20 / RX 19,
//       standby GPIO11, reset GPIO13 active LOW.
// v2.0: Airoha AG3352, GPS switch GPIO18, UART TX 19 / RX 20,
//       0.8V core rail enable GPIO10, RTC_INT GPIO11,
//       reset GPIO13 active HIGH.
// PCA9557 IO7 (GPS_HIGHT) reads HIGH on v2.0, LOW on v1.0.
#define EXP_PIN_GPS_VERSION             (7)
#define PIN_GPS_SWITCH_V2               (18)
#define PIN_GPS_0V8_EN                  (10)
#define PIN_GPS_RTC_INT                 (11)
extern int thinknode_m5_has_ag3352;
