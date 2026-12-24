#include "sdio.h"
extern "C" {
    #include "small_printf.h"
}

/* The clock of every wait (T322): the ITU's millisecond counter, 16 bits, counted by the hardware. It runs before the scheduler starts, in the host
   application, in a core application and in the recovery, and a task that is switched out does not stop it (the RTOS tick needs the running scheduler). A native test
   supplies its own. */
#ifndef SD_TIMER_MS
#include "itu.h"
#define SD_TIMER_MS() getMsTimer()
#endif

/* How a long wait gives the CPU away (T322 D3): in a task of the RTOS vTaskDelay (a tick is 5 ms at 200 Hz), nowhere else (before the scheduler runs, in the recovery, in a
   native test with no clock of its own) it polls. A native test supplies its own (sdio_fake.h: SD_SLEEP_MS_TEST). */
#if defined(SD_SLEEP_MS_TEST)
static inline int  sd_tick_ms(void) { return 5; }
static inline void sd_sleep_ticks(int t) { SD_SLEEP_MS_TEST(t * 5); }
#elif defined(OS)
#include "FreeRTOS.h"
#include "task.h"
static inline int  sd_tick_ms(void) { return xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED ? (int)portTICK_PERIOD_MS : 0; }
static inline void sd_sleep_ticks(int t) { vTaskDelay(t); }
#else
static inline int  sd_tick_ms(void) { return 0; }
static inline void sd_sleep_ticks(int) { }
#endif

/* Function to sense the presence of the card
   and write protect, if exists */
   
int sdio_sense(void)
{
    return (int)(SDIO_SWITCH >> 2); // invert, should be changed in HW
}

void sdio_init(void)
{
    SDIO_SPEED = 254;
    SDIO_CTRL  = SPI_FORCE_SS | SPI_LEVEL_SS;
    
    for(int i=0;i<100;i++) {
        SDIO_DATA = 0xff;
    }
    
    SDIO_CTRL = 0;
}

void sdio_send_command(uint8_t cmd, uint16_t paramx, uint16_t paramy)
{
    sd_stats.commands++;
    SDIO_DATA = 0xff;

    SDIO_CRC  = 0; // clear CRC
    SDIO_DATA = 0x40 | cmd;
	SDIO_DATA = (uint8_t)(paramx >> 8); /* MSB of parameter x */
	SDIO_DATA = (uint8_t)(paramx);      /* LSB of parameter x */
	SDIO_DATA = (uint8_t)(paramy >> 8); /* MSB of parameter y */
	SDIO_DATA = (uint8_t)(paramy);      /* LSB of parameter y */
    SDIO_DATA = SDIO_CRC;
}

uint32_t sdio_crc_errors = 0;
uint32_t sdio_crc_giveups = 0;
SdStats sd_stats;

/* CRC16-CCITT (poly 0x1021, init 0, MSB first): the CRC the card appends to every data block (SD Physical Layer spec) */
static const uint16_t crc16_table[256] = {
    0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50A5, 0x60C6, 0x70E7,
    0x8108, 0x9129, 0xA14A, 0xB16B, 0xC18C, 0xD1AD, 0xE1CE, 0xF1EF,
    0x1231, 0x0210, 0x3273, 0x2252, 0x52B5, 0x4294, 0x72F7, 0x62D6,
    0x9339, 0x8318, 0xB37B, 0xA35A, 0xD3BD, 0xC39C, 0xF3FF, 0xE3DE,
    0x2462, 0x3443, 0x0420, 0x1401, 0x64E6, 0x74C7, 0x44A4, 0x5485,
    0xA56A, 0xB54B, 0x8528, 0x9509, 0xE5EE, 0xF5CF, 0xC5AC, 0xD58D,
    0x3653, 0x2672, 0x1611, 0x0630, 0x76D7, 0x66F6, 0x5695, 0x46B4,
    0xB75B, 0xA77A, 0x9719, 0x8738, 0xF7DF, 0xE7FE, 0xD79D, 0xC7BC,
    0x48C4, 0x58E5, 0x6886, 0x78A7, 0x0840, 0x1861, 0x2802, 0x3823,
    0xC9CC, 0xD9ED, 0xE98E, 0xF9AF, 0x8948, 0x9969, 0xA90A, 0xB92B,
    0x5AF5, 0x4AD4, 0x7AB7, 0x6A96, 0x1A71, 0x0A50, 0x3A33, 0x2A12,
    0xDBFD, 0xCBDC, 0xFBBF, 0xEB9E, 0x9B79, 0x8B58, 0xBB3B, 0xAB1A,
    0x6CA6, 0x7C87, 0x4CE4, 0x5CC5, 0x2C22, 0x3C03, 0x0C60, 0x1C41,
    0xEDAE, 0xFD8F, 0xCDEC, 0xDDCD, 0xAD2A, 0xBD0B, 0x8D68, 0x9D49,
    0x7E97, 0x6EB6, 0x5ED5, 0x4EF4, 0x3E13, 0x2E32, 0x1E51, 0x0E70,
    0xFF9F, 0xEFBE, 0xDFDD, 0xCFFC, 0xBF1B, 0xAF3A, 0x9F59, 0x8F78,
    0x9188, 0x81A9, 0xB1CA, 0xA1EB, 0xD10C, 0xC12D, 0xF14E, 0xE16F,
    0x1080, 0x00A1, 0x30C2, 0x20E3, 0x5004, 0x4025, 0x7046, 0x6067,
    0x83B9, 0x9398, 0xA3FB, 0xB3DA, 0xC33D, 0xD31C, 0xE37F, 0xF35E,
    0x02B1, 0x1290, 0x22F3, 0x32D2, 0x4235, 0x5214, 0x6277, 0x7256,
    0xB5EA, 0xA5CB, 0x95A8, 0x8589, 0xF56E, 0xE54F, 0xD52C, 0xC50D,
    0x34E2, 0x24C3, 0x14A0, 0x0481, 0x7466, 0x6447, 0x5424, 0x4405,
    0xA7DB, 0xB7FA, 0x8799, 0x97B8, 0xE75F, 0xF77E, 0xC71D, 0xD73C,
    0x26D3, 0x36F2, 0x0691, 0x16B0, 0x6657, 0x7676, 0x4615, 0x5634,
    0xD94C, 0xC96D, 0xF90E, 0xE92F, 0x99C8, 0x89E9, 0xB98A, 0xA9AB,
    0x5844, 0x4865, 0x7806, 0x6827, 0x18C0, 0x08E1, 0x3882, 0x28A3,
    0xCB7D, 0xDB5C, 0xEB3F, 0xFB1E, 0x8BF9, 0x9BD8, 0xABBB, 0xBB9A,
    0x4A75, 0x5A54, 0x6A37, 0x7A16, 0x0AF1, 0x1AD0, 0x2AB3, 0x3A92,
    0xFD2E, 0xED0F, 0xDD6C, 0xCD4D, 0xBDAA, 0xAD8B, 0x9DE8, 0x8DC9,
    0x7C26, 0x6C07, 0x5C64, 0x4C45, 0x3CA2, 0x2C83, 0x1CE0, 0x0CC1,
    0xEF1F, 0xFF3E, 0xCF5D, 0xDF7C, 0xAF9B, 0xBFBA, 0x8FD9, 0x9FF8,
    0x6E17, 0x7E36, 0x4E55, 0x5E74, 0x2E93, 0x3EB2, 0x0ED1, 0x1EF0,
};
static const uint16_t crc16_t1[256] = {
    0x0000, 0x3331, 0x6662, 0x5553, 0xCCC4, 0xFFF5, 0xAAA6, 0x9997,
    0x89A9, 0xBA98, 0xEFCB, 0xDCFA, 0x456D, 0x765C, 0x230F, 0x103E,
    0x0373, 0x3042, 0x6511, 0x5620, 0xCFB7, 0xFC86, 0xA9D5, 0x9AE4,
    0x8ADA, 0xB9EB, 0xECB8, 0xDF89, 0x461E, 0x752F, 0x207C, 0x134D,
    0x06E6, 0x35D7, 0x6084, 0x53B5, 0xCA22, 0xF913, 0xAC40, 0x9F71,
    0x8F4F, 0xBC7E, 0xE92D, 0xDA1C, 0x438B, 0x70BA, 0x25E9, 0x16D8,
    0x0595, 0x36A4, 0x63F7, 0x50C6, 0xC951, 0xFA60, 0xAF33, 0x9C02,
    0x8C3C, 0xBF0D, 0xEA5E, 0xD96F, 0x40F8, 0x73C9, 0x269A, 0x15AB,
    0x0DCC, 0x3EFD, 0x6BAE, 0x589F, 0xC108, 0xF239, 0xA76A, 0x945B,
    0x8465, 0xB754, 0xE207, 0xD136, 0x48A1, 0x7B90, 0x2EC3, 0x1DF2,
    0x0EBF, 0x3D8E, 0x68DD, 0x5BEC, 0xC27B, 0xF14A, 0xA419, 0x9728,
    0x8716, 0xB427, 0xE174, 0xD245, 0x4BD2, 0x78E3, 0x2DB0, 0x1E81,
    0x0B2A, 0x381B, 0x6D48, 0x5E79, 0xC7EE, 0xF4DF, 0xA18C, 0x92BD,
    0x8283, 0xB1B2, 0xE4E1, 0xD7D0, 0x4E47, 0x7D76, 0x2825, 0x1B14,
    0x0859, 0x3B68, 0x6E3B, 0x5D0A, 0xC49D, 0xF7AC, 0xA2FF, 0x91CE,
    0x81F0, 0xB2C1, 0xE792, 0xD4A3, 0x4D34, 0x7E05, 0x2B56, 0x1867,
    0x1B98, 0x28A9, 0x7DFA, 0x4ECB, 0xD75C, 0xE46D, 0xB13E, 0x820F,
    0x9231, 0xA100, 0xF453, 0xC762, 0x5EF5, 0x6DC4, 0x3897, 0x0BA6,
    0x18EB, 0x2BDA, 0x7E89, 0x4DB8, 0xD42F, 0xE71E, 0xB24D, 0x817C,
    0x9142, 0xA273, 0xF720, 0xC411, 0x5D86, 0x6EB7, 0x3BE4, 0x08D5,
    0x1D7E, 0x2E4F, 0x7B1C, 0x482D, 0xD1BA, 0xE28B, 0xB7D8, 0x84E9,
    0x94D7, 0xA7E6, 0xF2B5, 0xC184, 0x5813, 0x6B22, 0x3E71, 0x0D40,
    0x1E0D, 0x2D3C, 0x786F, 0x4B5E, 0xD2C9, 0xE1F8, 0xB4AB, 0x879A,
    0x97A4, 0xA495, 0xF1C6, 0xC2F7, 0x5B60, 0x6851, 0x3D02, 0x0E33,
    0x1654, 0x2565, 0x7036, 0x4307, 0xDA90, 0xE9A1, 0xBCF2, 0x8FC3,
    0x9FFD, 0xACCC, 0xF99F, 0xCAAE, 0x5339, 0x6008, 0x355B, 0x066A,
    0x1527, 0x2616, 0x7345, 0x4074, 0xD9E3, 0xEAD2, 0xBF81, 0x8CB0,
    0x9C8E, 0xAFBF, 0xFAEC, 0xC9DD, 0x504A, 0x637B, 0x3628, 0x0519,
    0x10B2, 0x2383, 0x76D0, 0x45E1, 0xDC76, 0xEF47, 0xBA14, 0x8925,
    0x991B, 0xAA2A, 0xFF79, 0xCC48, 0x55DF, 0x66EE, 0x33BD, 0x008C,
    0x13C1, 0x20F0, 0x75A3, 0x4692, 0xDF05, 0xEC34, 0xB967, 0x8A56,
    0x9A68, 0xA959, 0xFC0A, 0xCF3B, 0x56AC, 0x659D, 0x30CE, 0x03FF,
};
static const uint16_t crc16_t2[256] = {
    0x0000, 0x3730, 0x6E60, 0x5950, 0xDCC0, 0xEBF0, 0xB2A0, 0x8590,
    0xA9A1, 0x9E91, 0xC7C1, 0xF0F1, 0x7561, 0x4251, 0x1B01, 0x2C31,
    0x4363, 0x7453, 0x2D03, 0x1A33, 0x9FA3, 0xA893, 0xF1C3, 0xC6F3,
    0xEAC2, 0xDDF2, 0x84A2, 0xB392, 0x3602, 0x0132, 0x5862, 0x6F52,
    0x86C6, 0xB1F6, 0xE8A6, 0xDF96, 0x5A06, 0x6D36, 0x3466, 0x0356,
    0x2F67, 0x1857, 0x4107, 0x7637, 0xF3A7, 0xC497, 0x9DC7, 0xAAF7,
    0xC5A5, 0xF295, 0xABC5, 0x9CF5, 0x1965, 0x2E55, 0x7705, 0x4035,
    0x6C04, 0x5B34, 0x0264, 0x3554, 0xB0C4, 0x87F4, 0xDEA4, 0xE994,
    0x1DAD, 0x2A9D, 0x73CD, 0x44FD, 0xC16D, 0xF65D, 0xAF0D, 0x983D,
    0xB40C, 0x833C, 0xDA6C, 0xED5C, 0x68CC, 0x5FFC, 0x06AC, 0x319C,
    0x5ECE, 0x69FE, 0x30AE, 0x079E, 0x820E, 0xB53E, 0xEC6E, 0xDB5E,
    0xF76F, 0xC05F, 0x990F, 0xAE3F, 0x2BAF, 0x1C9F, 0x45CF, 0x72FF,
    0x9B6B, 0xAC5B, 0xF50B, 0xC23B, 0x47AB, 0x709B, 0x29CB, 0x1EFB,
    0x32CA, 0x05FA, 0x5CAA, 0x6B9A, 0xEE0A, 0xD93A, 0x806A, 0xB75A,
    0xD808, 0xEF38, 0xB668, 0x8158, 0x04C8, 0x33F8, 0x6AA8, 0x5D98,
    0x71A9, 0x4699, 0x1FC9, 0x28F9, 0xAD69, 0x9A59, 0xC309, 0xF439,
    0x3B5A, 0x0C6A, 0x553A, 0x620A, 0xE79A, 0xD0AA, 0x89FA, 0xBECA,
    0x92FB, 0xA5CB, 0xFC9B, 0xCBAB, 0x4E3B, 0x790B, 0x205B, 0x176B,
    0x7839, 0x4F09, 0x1659, 0x2169, 0xA4F9, 0x93C9, 0xCA99, 0xFDA9,
    0xD198, 0xE6A8, 0xBFF8, 0x88C8, 0x0D58, 0x3A68, 0x6338, 0x5408,
    0xBD9C, 0x8AAC, 0xD3FC, 0xE4CC, 0x615C, 0x566C, 0x0F3C, 0x380C,
    0x143D, 0x230D, 0x7A5D, 0x4D6D, 0xC8FD, 0xFFCD, 0xA69D, 0x91AD,
    0xFEFF, 0xC9CF, 0x909F, 0xA7AF, 0x223F, 0x150F, 0x4C5F, 0x7B6F,
    0x575E, 0x606E, 0x393E, 0x0E0E, 0x8B9E, 0xBCAE, 0xE5FE, 0xD2CE,
    0x26F7, 0x11C7, 0x4897, 0x7FA7, 0xFA37, 0xCD07, 0x9457, 0xA367,
    0x8F56, 0xB866, 0xE136, 0xD606, 0x5396, 0x64A6, 0x3DF6, 0x0AC6,
    0x6594, 0x52A4, 0x0BF4, 0x3CC4, 0xB954, 0x8E64, 0xD734, 0xE004,
    0xCC35, 0xFB05, 0xA255, 0x9565, 0x10F5, 0x27C5, 0x7E95, 0x49A5,
    0xA031, 0x9701, 0xCE51, 0xF961, 0x7CF1, 0x4BC1, 0x1291, 0x25A1,
    0x0990, 0x3EA0, 0x67F0, 0x50C0, 0xD550, 0xE260, 0xBB30, 0x8C00,
    0xE352, 0xD462, 0x8D32, 0xBA02, 0x3F92, 0x08A2, 0x51F2, 0x66C2,
    0x4AF3, 0x7DC3, 0x2493, 0x13A3, 0x9633, 0xA103, 0xF853, 0xCF63,
};
static const uint16_t crc16_t3[256] = {
    0x0000, 0x76B4, 0xED68, 0x9BDC, 0xCAF1, 0xBC45, 0x2799, 0x512D,
    0x85C3, 0xF377, 0x68AB, 0x1E1F, 0x4F32, 0x3986, 0xA25A, 0xD4EE,
    0x1BA7, 0x6D13, 0xF6CF, 0x807B, 0xD156, 0xA7E2, 0x3C3E, 0x4A8A,
    0x9E64, 0xE8D0, 0x730C, 0x05B8, 0x5495, 0x2221, 0xB9FD, 0xCF49,
    0x374E, 0x41FA, 0xDA26, 0xAC92, 0xFDBF, 0x8B0B, 0x10D7, 0x6663,
    0xB28D, 0xC439, 0x5FE5, 0x2951, 0x787C, 0x0EC8, 0x9514, 0xE3A0,
    0x2CE9, 0x5A5D, 0xC181, 0xB735, 0xE618, 0x90AC, 0x0B70, 0x7DC4,
    0xA92A, 0xDF9E, 0x4442, 0x32F6, 0x63DB, 0x156F, 0x8EB3, 0xF807,
    0x6E9C, 0x1828, 0x83F4, 0xF540, 0xA46D, 0xD2D9, 0x4905, 0x3FB1,
    0xEB5F, 0x9DEB, 0x0637, 0x7083, 0x21AE, 0x571A, 0xCCC6, 0xBA72,
    0x753B, 0x038F, 0x9853, 0xEEE7, 0xBFCA, 0xC97E, 0x52A2, 0x2416,
    0xF0F8, 0x864C, 0x1D90, 0x6B24, 0x3A09, 0x4CBD, 0xD761, 0xA1D5,
    0x59D2, 0x2F66, 0xB4BA, 0xC20E, 0x9323, 0xE597, 0x7E4B, 0x08FF,
    0xDC11, 0xAAA5, 0x3179, 0x47CD, 0x16E0, 0x6054, 0xFB88, 0x8D3C,
    0x4275, 0x34C1, 0xAF1D, 0xD9A9, 0x8884, 0xFE30, 0x65EC, 0x1358,
    0xC7B6, 0xB102, 0x2ADE, 0x5C6A, 0x0D47, 0x7BF3, 0xE02F, 0x969B,
    0xDD38, 0xAB8C, 0x3050, 0x46E4, 0x17C9, 0x617D, 0xFAA1, 0x8C15,
    0x58FB, 0x2E4F, 0xB593, 0xC327, 0x920A, 0xE4BE, 0x7F62, 0x09D6,
    0xC69F, 0xB02B, 0x2BF7, 0x5D43, 0x0C6E, 0x7ADA, 0xE106, 0x97B2,
    0x435C, 0x35E8, 0xAE34, 0xD880, 0x89AD, 0xFF19, 0x64C5, 0x1271,
    0xEA76, 0x9CC2, 0x071E, 0x71AA, 0x2087, 0x5633, 0xCDEF, 0xBB5B,
    0x6FB5, 0x1901, 0x82DD, 0xF469, 0xA544, 0xD3F0, 0x482C, 0x3E98,
    0xF1D1, 0x8765, 0x1CB9, 0x6A0D, 0x3B20, 0x4D94, 0xD648, 0xA0FC,
    0x7412, 0x02A6, 0x997A, 0xEFCE, 0xBEE3, 0xC857, 0x538B, 0x253F,
    0xB3A4, 0xC510, 0x5ECC, 0x2878, 0x7955, 0x0FE1, 0x943D, 0xE289,
    0x3667, 0x40D3, 0xDB0F, 0xADBB, 0xFC96, 0x8A22, 0x11FE, 0x674A,
    0xA803, 0xDEB7, 0x456B, 0x33DF, 0x62F2, 0x1446, 0x8F9A, 0xF92E,
    0x2DC0, 0x5B74, 0xC0A8, 0xB61C, 0xE731, 0x9185, 0x0A59, 0x7CED,
    0x84EA, 0xF25E, 0x6982, 0x1F36, 0x4E1B, 0x38AF, 0xA373, 0xD5C7,
    0x0129, 0x779D, 0xEC41, 0x9AF5, 0xCBD8, 0xBD6C, 0x26B0, 0x5004,
    0x9F4D, 0xE9F9, 0x7225, 0x0491, 0x55BC, 0x2308, 0xB8D4, 0xCE60,
    0x1A8E, 0x6C3A, 0xF7E6, 0x8152, 0xD07F, 0xA6CB, 0x3D17, 0x4BA3,
};

/* The same CRC four bytes a step (T322): crc16_table is "one byte, then 0 zero bytes", crc16_t1 .. t3 are "one byte, then 1 .. 3 zero bytes".
   The first two bytes of the step meet the old CRC, so crc16_t3 / t2 take (crc ^ b0b1), the last two bytes are looked up alone. */
static inline uint16_t crc16_step4(uint16_t crc, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3)
{
    uint16_t x = (uint16_t)(crc ^ ((b0 << 8) | b1));
    return (uint16_t)(crc16_t3[x >> 8] ^ crc16_t2[x & 0xFF] ^ crc16_t1[b2] ^ crc16_table[b3]);
}

/* a 32-bit load of SDIO_DATA_32 holds four SPI bytes, the first one in the low byte (bus_converter) */
static inline uint16_t crc16_word(uint16_t crc, uint32_t w)
{
    return crc16_step4(crc, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24));
}

uint16_t sdio_crc16(const uint8_t *p, int len)
{
    uint16_t crc = 0;
    while(len >= 4) {
        crc = crc16_step4(crc, p[0], p[1], p[2], p[3]);
        p += 4;
        len -= 4;
    }
    while(len--) {
        crc = (uint16_t)((crc << 8) ^ crc16_table[(crc >> 8) ^ *(p++)]);
    }
    return crc;
}

void sdio_set_speed(int speed)
{
    SDIO_SPEED = (uint8_t)speed;
}

int sdio_set_rw_speed(int safe, int iob)
{
#ifdef SDIO_IGNORE_CAP /* the control of the native test: always the fast divider */
    int speed = iob;
#else
    int speed = (SDIO_CTRL & SDIO_CAP_IOB) ? iob : safe;
#endif
    sdio_set_speed(speed);
    return speed;
}


/* SSn low for as long as the caller says, not only for the byte (a multi-block transfer must not see the card deselected between two bytes) */
void sdio_hold_ss(bool hold)
{
    SDIO_CTRL = hold ? SPI_FORCE_SS : 0; /* force with level 0 = SSn low; 0 = the block raises SSn after every byte again */
}

/* How often a wait looks at the timer: the timer costs a few bus reads, a poll is one SPI byte (0.77 us at 12.5 MHz, 0.45 us at 25 MHz) */
#define SD_TIMER_EVERY 16

/* true when `ms` milliseconds have passed since t0. The counter has 1 ms steps and t0 was read somewhere inside a step: "more than ms" steps is at
   least `ms` of real time. 16 bits wrap after 65 s; a wait is at most a second. */
static inline bool sd_expired(uint16_t t0, int ms)
{
    return (uint16_t)(SD_TIMER_MS() - t0) > (uint16_t)ms;
}

/* first byte other than 0xFF; 0xFF when the line stayed high for `ms` milliseconds */
uint8_t sdio_wait_token(int ms)
{
    uint8_t b = SDIO_DATA;
    if(b != 0xFF)
        return b;
    uint16_t t0 = SD_TIMER_MS();
    for(unsigned n = 1; ; n++) {
        b = SDIO_DATA;
        if(b != 0xFF)
            return b;
        if(n % SD_TIMER_EVERY == 0 && sd_expired(t0, ms))
            return 0xFF;
    }
}

/* until the card releases the line (a byte of 0xFF); false when it was busy (low) for `ms` milliseconds. The common case, a card that is not busy,
   reads one byte and no timer. */
bool sdio_wait_ready(int ms)
{
    if(SDIO_DATA == 0xFF)
        return true;
    uint16_t t0 = SD_TIMER_MS();
    for(unsigned n = 1; ; n++) {
        if(SDIO_DATA == 0xFF)
            return true;
        if(n % SD_TIMER_EVERY == 0 && sd_expired(t0, ms))
            return false;
    }
}

/* Does the gateware's SDIO_CRC hold the right CRC7 of the bytes sent since it was cleared? Two commands whose CRC bytes are fixed by the specification
   (CMD0 0x95, CMD8 0x87). SSn is forced high, the card sees clocks and no command. A gateware whose SPI block was built without the CRC (g_crc false)
   reads 0x00. */
bool sdio_crc7_selftest(void)
{
    static const uint8_t cmd[2][5] = { { 0x40, 0x00, 0x00, 0x00, 0x00 }, { 0x48, 0x00, 0x00, 0x01, 0xAA } };
    static const uint8_t want[2] = { 0x95, 0x87 };
    bool ok = true;
    SDIO_CTRL = SPI_FORCE_SS | SPI_LEVEL_SS;
    for(int k=0; k<2; k++) {
        SDIO_CRC = 0;
        for(int i=0; i<5; i++)
            SDIO_DATA = cmd[k][i];
        if((uint8_t)SDIO_CRC != want[k])
            ok = false;
    }
    SDIO_CTRL = 0;
    return ok;
}

/* The 512 bytes of a block, whose start token the caller has seen, and its CRC16. 0 = ok, SDIO_ERR_CRC = mismatch (the caller reads the block again) */
uint8_t sdio_read_data(uint8_t *buf)
{
    uintptr_t ul = (uintptr_t)buf;
    uint16_t crc = 0;
    if((ul & 3)==0) {
        uint32_t *pul = (uint32_t *)buf;
        for(int i=0;i<128;i++) {
            uint32_t w = SDIO_DATA_32;
            *(pul++) = w;
            crc = crc16_word(crc, w); /* the CRC of the words just stored: no second pass over the buffer */
        }
    } else {
        for(int i=0;i<512;i++) {
            buf[i] = SDIO_DATA;
        }
        crc = sdio_crc16(buf, 512);
    }

    /* CRC16 of the 512 bytes, high byte first; a mismatch is reported, the caller reads the block again */
    uint16_t rx_crc = (uint16_t)(SDIO_DATA << 8);
    rx_crc |= SDIO_DATA;
#ifndef SDIO_NO_CRC_CHECK
    if(crc != rx_crc) {
        sdio_crc_errors++;
        return SDIO_ERR_CRC;
    }
#else
    (void)crc; (void)rx_crc;
#endif
    return 0;
}

uint8_t sdio_read_block(uint8_t *buf)
{
    uint8_t b = sdio_wait_token(SD_TOKEN_MS);
    if(b != 0xFE)
        return b; // 0xFF = timeout, else the card's error token
    return sdio_read_data(buf);
}

/* A block of the write: the token (0xFE single block, 0xFC multi block), the 512 bytes, the CRC16 and the card's data response.
   The CRC bytes are the real ones when `with_crc` (the card was told CMD59), else 0xFF 0xFF, which a card in SPI mode ignores.
   Returns the data response & 0x1F: 0x05 accepted, 0x0B CRC error, 0x0D write error. The busy time after it is sdio_wait_ready(). */
uint8_t sdio_write_data(const uint8_t *buf, uint8_t token, bool with_crc)
{
    uintptr_t ul = (uintptr_t)buf;
    uint16_t crc = with_crc ? sdio_crc16(buf, 512) : 0xFFFF;

    SDIO_DATA = token; // start of block
    if((ul & 3)==0) {
        const uint32_t *pul = (const uint32_t *)buf;
        for(int i=0;i<128;i++) {
            SDIO_DATA_32 = *(pul++);
        }
    } else {
        for(int i=0;i<512;i++) {
            SDIO_DATA = *(buf++);
        }
    }
    SDIO_DATA = (uint8_t)(crc >> 8);
    SDIO_DATA = (uint8_t)crc;
    return (uint8_t)(SDIO_DATA & 0x1F); // the data response: the byte after the CRC
}

/* CMD12 in SPI mode. The card stops sending at the end bit of the command; the one byte it may still have been clocking is the stuff byte, which
   the specification has the host discard, and the R1 follows within 8 bytes (NCR). The value of that byte cannot tell the R1 from a data byte (both
   have bit 7 clear), so the driver does not try: it discards exactly the one byte the specification names, takes the first byte with bit 7 clear after
   it, and then insists on what a stopped card does and a card that still sends does not: after the busy time the line is idle, 0xFF, for four bytes.
   0 = stopped (R1 0x00), 1..0x7F = R1 with error bits (the card answered, the caller counts it) but for the CRC bit (0x08) and the illegal-command bit (0x04) with
   a line that is not idle after it: such an R1 did not carry CMD12 out and the card may still be streaming, so SDIO_ERR_REFUSED (the caller sends it again). Illegal
   command from a card that is idle afterwards is a card that was not in a transfer (nothing to stop): returned as R1. SDIO_ERR_NORESP = no R1, the line idle,
   SDIO_ERR_BUSY = still busy after `busy_ms` (the card is NOT touched again: no second CMD12, no reset), SDIO_ERR_STRAY = the line was not idle
   after the busy. SSn must be held by the caller. */
uint8_t sdio_stop_transmission(int busy_ms)
{
    uint8_t r1 = 0xFF;
    sdio_send_command(SDIO_CMD_STOP, 0, 0);
    uint8_t stuff = SDIO_DATA;
    (void)stuff;
    for(int i=0; i<8; i++) {
        r1 = SDIO_DATA;
        if(!(r1 & 0x80))
            break;
    }
    if(r1 & 0x80)
        return SDIO_ERR_NORESP;
    if(r1 & 0x08)
        return SDIO_ERR_REFUSED;
    if(r1 & 0x04) { /* illegal command: a card that is not in a transfer says so (and is idle after it), a card that streams on did not carry CMD12 out */
        for(int i=0; i<4; i++) {
            if(SDIO_DATA != 0xFF)
                return SDIO_ERR_REFUSED;
        }
        return r1;
    }
    if(!sdio_wait_ready(busy_ms))
        return SDIO_ERR_BUSY;
    for(int i=0; i<4; i++) {
        if(SDIO_DATA != 0xFF)
            return SDIO_ERR_STRAY;
    }
    return r1;
}


/* ---- T322 D3: the streaming block ---------------------------------------------------------------------------------------------------------------------------------- */

/* The one read that tells the blocks apart. On Gideon's block and on T149's the offset 0x1C is an alias of the CRC7 register (offset 0x0C): a value that is always odd,
   no side effect. Only a 0xA6 here lets the driver touch any other offset above 0x0F (each of them is an alias of a live register on the old block). */
bool sdio_card_gone(void)
{
    if(sdio_sense() & SD_CARD_DETECT)
        return false;
    uint16_t t0 = SD_TIMER_MS();
    for(unsigned n = 0; n < 4000; n++) { /* 8 ms by the timer (a bounded count too: a test whose clock stands still) */
        if(sdio_sense() & SD_CARD_DETECT)
            return false;
        if(n % 8 == 0 && sd_expired(t0, 8))
            break;
    }
    return true;
}

bool sdio_engine_stop(void)
{
    uint16_t t0 = SD_TIMER_MS();
    if(!(SDIO_REG8(SDIO_E_CMD) & 1))
        return true;
    SDIO_REG8(SDIO_E_CMD) = SDIO_E_ABORT;
    for(unsigned n = 0; ; n++) {
        if(!(SDIO_REG8(SDIO_E_CMD) & 1))
            return true;
        if(n % 8 == 0 && sd_expired(t0, SDIO_ENG_ABORT_MS))
            return false;
    }
}

bool sdio_engine_present(void)
{
    if(SDIO_REG8(SDIO_E_CAP) != SDIO_CAP_ID)
        return false;
    return SDIO_REG8(SDIO_E_VERSION) >= 1 && (SDIO_REG8(SDIO_E_FEATURES) & 7) == 7; /* engine, sample delay, abort */
}

void sdio_set_smp(uint8_t k)
{
    SDIO_REG8(SDIO_E_SMP) = (uint8_t)(k & 3);
}

/* The engine takes a buffer as it is when it is 4-aligned and lies in the DDR2 window below 64 MiB (the CPU's address is the DDR2 byte address, as for the USB
   engine). A native test maps its own memory (SD_DMA_ADDR_TEST). */
bool sdio_dma_addr(const void *p, int len, uint32_t *addr)
{
#ifdef SD_DMA_ADDR_TEST
    return SD_DMA_ADDR_TEST(p, len, addr);
#else
    uintptr_t u = (uintptr_t)p;
    if((u & 3) || len <= 0 || u >= SDIO_ENG_MAX_ADDR || (uintptr_t)len > SDIO_ENG_MAX_ADDR - u)
        return false;
    *addr = (uint32_t)u;
    return true;
#endif
}

static inline void reg16(unsigned off, unsigned v)
{
    SDIO_REG8(off) = (uint8_t)v;
    SDIO_REG8(off + 1) = (uint8_t)(v >> 8);
}

/* One run of the engine. The block is told the address, the count and the two limits (the block's own real-time limits, TOKEN_MS and BUSY_MS), then CMD. A long run is slept
   through: the time one block takes is 514 bytes at the byte time of the divider in SDIO_SPEED (16 x (div + 1) clocks of 10 ns), so a transfer of `n` blocks is waited for until
   shortly before its end (never in a critical section: the engine needs nothing from the CPU), a short one and the last milliseconds are polled. A run that takes longer than the
   estimate (a slow card) is slept through a tick at a time. A run that does not end within its own limits (blocks x (TOKEN_MS + BUSY_MS) and a margin; the block has these limits
   itself) is aborted; one that is still active SDIO_ENG_ABORT_MS (140) after ABORT is reported as SDIO_F_HUNG (the block itself waits up to 128 ms for an outstanding memory access after ABORT). */
void sdio_engine_run(bool write, uint32_t addr, unsigned blocks, int token_ms, int busy_ms, SdEngine *r)
{
    r->fault = 0; r->errval = 0; r->good = 0; r->collide = false;
    uint8_t sync = SDIO_CTRL; /* the registers of the old block wait for the byte on the wire: no byte of the register path is still being clocked when the engine starts */
    (void)sync;
    SDIO_REG8(SDIO_E_ADDR + 0) = (uint8_t)addr;
    SDIO_REG8(SDIO_E_ADDR + 1) = (uint8_t)(addr >> 8);
    SDIO_REG8(SDIO_E_ADDR + 2) = (uint8_t)(addr >> 16);
    SDIO_REG8(SDIO_E_ADDR + 3) = (uint8_t)(addr >> 24);
    reg16(SDIO_E_BLOCKS, blocks);
    reg16(SDIO_E_TOKEN_MS, (unsigned)token_ms);
    reg16(SDIO_E_BUSY_MS, (unsigned)busy_ms);
    uint16_t prev = SD_TIMER_MS();
    uint32_t el = 0; /* ms since the start, summed from 16-bit steps (the counter wraps after 65 s, a run of 256 blocks may take longer than that on a card at its limits) */
    SDIO_REG8(SDIO_E_CMD) = write ? (SDIO_E_START | SDIO_E_WRITE) : SDIO_E_START;

    /* the byte time of the divider is 16 x (div + 1) clocks of 10 ns; a block is 514 of them */
    unsigned div = SDIO_SPEED;
    uint32_t us_block = (uint32_t)((514ull * 160ull * (div + 1)) / 1000ull) + 1;
    uint32_t est_ms = (uint32_t)(((uint64_t)blocks * us_block) / 1000ull);
    uint32_t limit_ms = (uint32_t)blocks * (uint32_t)(token_ms + busy_ms + 2) + 200;
    bool aborted = false;
    uint8_t st;
    for(;;) {
        st = SDIO_REG8(SDIO_E_CMD); /* the first read is ordered after the write of CMD by the bus: the start is seen, never a flag of the run before */
        if(!(st & 1))
            break;
        uint16_t now = SD_TIMER_MS();
        el += (uint16_t)(now - prev);
        prev = now;
        if(!aborted && el > limit_ms) { /* the block has these limits itself: it is stuck. ABORT ends a block that is alive */
            SDIO_REG8(SDIO_E_CMD) = SDIO_E_ABORT;
            aborted = true;
            el = 0;
            limit_ms = SDIO_ENG_ABORT_MS;
            continue;
        }
        if(aborted && el > limit_ms) { /* still active after ABORT and the 128 ms the block waits for an outstanding memory access: the buffer is not given back as long as STATUS bit 0 reads 1 (the call that gets HUNG gives the card up) */
            r->fault = SDIO_F_HUNG;
            return;
        }
        int tick = sd_tick_ms();
        if(tick > 0 && !aborted) {
            if(el > est_ms + 2) { /* slower than a card at its best: a tick at a time, no busy loop */
                sd_sleep_ticks(1);
            } else {
                uint32_t good = (uint32_t)SDIO_REG8(SDIO_E_GOOD) | ((uint32_t)SDIO_REG8(SDIO_E_GOOD + 1) << 8);
                uint32_t left_ms = (uint32_t)(((uint64_t)(blocks > good ? blocks - good : 0) * us_block) / 1000ull);
                if(left_ms >= (uint32_t)tick * 2)
                    sd_sleep_ticks((int)(left_ms / (uint32_t)tick) - 1); /* wake up a tick before the end, the rest is polled */
            }
        }
    }
    r->fault = (uint8_t)(st >> 4);
    r->collide = (st & 8) != 0;
    r->errval = SDIO_REG8(SDIO_E_ERRVAL);
    r->good = (uint16_t)(SDIO_REG8(SDIO_E_GOOD) | ((uint16_t)SDIO_REG8(SDIO_E_GOOD + 1) << 8));
}
