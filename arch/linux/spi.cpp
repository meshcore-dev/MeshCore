// The Arduino SPI class on an SPI device of the kernel (spidev).

#include <SPI.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/spi/spidev.h>

SPIClass SPI;

SPIClass::SPIClass(const char* dev) { setDevice(dev); }

void SPIClass::setDevice(const char* dev) {
  if (dev && *dev) snprintf(_dev, sizeof(_dev), "%s", dev);
}

void SPIClass::begin() {
  if (_fd >= 0) return;
  _fd = open(_dev, O_RDWR | O_CLOEXEC);
  if (_fd < 0) {
    fprintf(stderr, "SPI: cannot open %s: %s\n", _dev, strerror(errno));
    exit(1);
  }
  beginTransaction(_settings);
}

void SPIClass::end() {
  if (_fd >= 0) close(_fd);
  _fd = -1;
}

void SPIClass::beginTransaction(SPISettings settings) {
  _settings = settings;
  if (_fd < 0) return;
  uint8_t mode = settings.dataMode & 0x03;
  if (settings.bitOrder == LSBFIRST) mode |= SPI_LSB_FIRST;
  ioctl(_fd, SPI_IOC_WR_MODE, &mode);
}

uint8_t SPIClass::transfer(uint8_t data) {
  uint8_t in = 0;
  transfer(&data, &in, 1);
  return in;
}

void SPIClass::transfer(const uint8_t* tx, uint8_t* rx, size_t len) {
  if (_fd < 0 || len == 0) return;
  struct spi_ioc_transfer xfer;
  memset(&xfer, 0, sizeof(xfer));
  xfer.tx_buf = (unsigned long)tx;
  xfer.rx_buf = (unsigned long)rx;
  xfer.len = len;
  xfer.speed_hz = _settings.clock;
  xfer.bits_per_word = 8;
  if (ioctl(_fd, SPI_IOC_MESSAGE(1), &xfer) < 0) {
    fprintf(stderr, "SPI: transfer on %s failed: %s\n", _dev, strerror(errno));
    if (rx) memset(rx, 0, len);
  }
}
