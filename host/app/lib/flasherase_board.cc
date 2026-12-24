// T358 D17: the board's port of flasherase.h: the SPI flash controller's registers as a FlashSpi (the same ones as flashlock_board.cc and w25q_flash.cc use), and the scheduler
// held for the wait.
//
// Why the scheduler and not a critical section: w25q_flash.cc holds the interrupts off from the command to the end of the erase (portENTER_CRITICAL), 45 ms per sector; a block of
// 64 KiB takes 150 ms (2 s at most), and the tick, USB and the network would be off that long. While the chip is BUSY it answers nothing but Read Status Register, so no other user may
// clock a byte in that time. Every other user is a task: all methods of the W25Q driver are one critical section each, flashlock_board.cc the same, and no interrupt handler touches the
// chip (the only caller from a driver's init, rmii_interface.cc, runs at start in a task). vTaskSuspendAll() keeps every other task off the CPU, the interrupts stay on: the tick is
// counted (xTaskResumeAll replays it) and the devices are served. There is one CPU.
#include "flasherase.h"
#include "w25q_flash.h"
#include "FreeRTOS.h"
#include "task.h"

namespace {
struct EraseSpi : FlashSpi {
    void begin() { SPI_FLASH_CTRL = SPI_FORCE_SS; }
    void send(uint8_t out) { SPI_FLASH_DATA = out; }
    uint8_t recv() { return SPI_FLASH_DATA; }
    void end() { SPI_FLASH_CTRL = SPI_FORCE_SS | SPI_LEVEL_SS; }
    bool wait_idle(int ms)
    {
        const uint16_t start = getMsTimer();                   // a 16 bit millisecond timer of the hardware (itu.h), as in w25q_flash.cc wait_ready()
        for (;;) {
            SPI_FLASH_CTRL = SPI_FORCE_SS;
            SPI_FLASH_DATA = W25Q_ReadStatusRegister1;
            const uint8_t s = SPI_FLASH_DATA;
            SPI_FLASH_CTRL = SPI_FORCE_SS | SPI_LEVEL_SS;
            if (!(s & 1)) {
                return true;
            }
            if ((uint16_t)(getMsTimer() - start) > (uint16_t)ms) {
                return false;
            }
        }
    }
};

bool board_block(uint32_t chip_addr, uint32_t bytes)
{
    static EraseSpi spi;
    vTaskSuspendAll();
    const bool ok = fe_w25q_erase(spi, chip_addr, bytes);
    xTaskResumeAll();
    return ok;
}

struct Register {
    Register() { fe_block_hook() = board_block; }
};
Register g_register;
}
