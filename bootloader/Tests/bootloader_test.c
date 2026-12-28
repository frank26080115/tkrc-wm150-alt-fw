/* Exercise HID v4 through the firmware IRQ, parser and flash writer with
 * synthetic images or an offline capture from tools/check_release.py. */
#include "beep.h"
#include "board.h"
#include "boot.h"
#include "config.h"
#include "flash.h"
#include "gd32f10x_crc.h"
#include "gd32f10x_fmc.h"
#include "hid.h"
#include "usb.h"
#include "usbd_lld_regs.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#ifdef NDEBUG
#error "Bootloader tests require assertions"
#endif

#define PMA_WORD(offset) REG32(USBD_RAM_BASE + 2U * (offset))
#define HEADER_OFFSET 0x104U
#define CHUNK_SIZE 56U
#define LAST_CHUNK ((PAGE_SIZE - 1U) / CHUNK_SIZE)

enum { START = 1, FINISH = 2, PAGE_ACK = 3, COMMAND_PAGE = 0xFF };

static uint32_t registers[0x800 / 4];
/* Include both settings pages as sentinels past the writable application. */
_Static_assert(APP_END + 2 * PAGE_SIZE == 0x08020000U, "Settings must end at flash limit");
static uint32_t flash_bank[(0x08020000U - APP_BASE) / 4];
static uint8_t image[APP_END - APP_BASE];
static unsigned image_size;
static uint32_t session = 0x12345678;
static uint32_t fail_at;
static unsigned erases;
uint32_t mock_control = FMC_CTL0_LK;
unsigned mock_clocks;
static uint32_t crc_register, crc_input;
static unsigned crc_words;

// -----------------------------------------------------------------------------
// CRC, flash controller and USB register model
// -----------------------------------------------------------------------------

void crc_data_register_reset(void)
{
    assert(mock_clocks & RCU_CRC);
    crc_register = UINT32_MAX;
    crc_words = 0;
}

/* Process the preceding store on the next port access. Model the GD32's
 * MSB-first polynomial independently of the reflected zlib fixtures. */
uint32_t crc_data_register_read(void)
{
    assert((mock_clocks & RCU_CRC) && crc_words);
    crc_register ^= crc_input;
    for (unsigned i = 0; i < 32; ++i)
    {
        crc_register = (crc_register << 1) ^ ((crc_register >> 31) ? 0x04C11DB7U : 0U);
    }
    return crc_register;
}

uint32_t *mock_crc_port(void)
{
    if (crc_words)
    {
        crc_data_register_read();
    }
    ++crc_words;
    return &crc_input;
}

uint32_t *mock_register(uint32_t address)
{
    assert((address & 3) == 0);
    if (address >= USBD_BASE && address < USBD_BASE + sizeof(registers))
    {
        return &registers[(address - USBD_BASE) / 4];
    }
    assert(address >= APP_BASE && address < APP_END);
    return &flash_bank[(address - APP_BASE) / 4];
}

uint16_t mock_read16(uint32_t address)
{
    assert(!(address & 1));
    return (uint16_t)(REG32(address & ~3U) >> (8 * (address & 2)));
}

void fmc_bank0_unlock(void)
{
    assert(mock_control == FMC_CTL0_LK);
    mock_control = 0;
}

void fmc_bank0_lock(void)
{
    mock_control = FMC_CTL0_LK;
}

void fmc_flag_clear(uint32_t flag)
{
    assert(flag >= FMC_FLAG_BANK0_END && flag <= FMC_FLAG_BANK0_WPERR);
}

int fmc_page_erase(uint32_t address)
{
    assert(!mock_control && address >= APP_BASE && address <= APP_END - PAGE_SIZE);
    assert(address % PAGE_SIZE == 0);
    ++erases;
    memset(mock_register(address), 0xFF, PAGE_SIZE);
    return FMC_READY;
}

int fmc_halfword_program(uint32_t address, uint16_t value)
{
    assert(!mock_control && address >= APP_BASE && address < APP_END);
    /* The high halfword of the stack vector must be committed last. */
    assert(REG16(APP_BASE + 2) == UINT16_MAX && REG16(address) == UINT16_MAX);
    if (address == fail_at)
    {
        return FMC_PGERR;
    }
    memcpy((uint8_t *)flash_bank + (address - APP_BASE), &value, 2);
    return FMC_READY;
}

void boot_delay_ms(uint32_t duration)
{
    (void)duration;
}

#if WM_BOOT_BEEPS
static uint16_t ticks;
static int tone;

void board_beep_init(void)
{
    ticks = UINT16_MAX - 100;
    tone = 0;
}

void board_beep_output(int on)
{
    assert(on != tone);
    tone = on;
}

uint16_t board_beep_ticks(void)
{
    return ticks;
}

void board_beep_shutdown(void)
{
    tone = 0;
}

static void advance_beep(unsigned ms, int busy, int audible)
{
    ticks += ms * BOOT_TICKS_PER_MS;
    assert(beep_poll() == busy);
    assert(tone == audible);
}
#endif

// -----------------------------------------------------------------------------
// Host transactions
// -----------------------------------------------------------------------------

static void bus_reset(void)
{
    memset(registers, 0, sizeof(registers));
    USBD_INTF = INTF_RSTIF;
    USBD_LP_CAN0_RX0_IRQHandler();
    assert(USBD_DADDR == DADDR_USBEN);
    assert(!USB_Configured());
    assert(PMA_WORD(6) == 0x8400);
}

static void receive(const uint8_t *bytes, unsigned length, int setup)
{
    assert(setup || (USBD_EPxCS(0) & EPxCS_RX_STA) == EPRX_VALID);
    for (unsigned i = 0; i < length; i += 2)
    {
        PMA_WORD(PMA_WORD(4) + i) = bytes[i] | ((uint32_t)bytes[i + 1] << 8);
    }
    PMA_WORD(6) = 0x8400 | length;
    if (!setup)
    {
        USBD_EP_RX_STAT_SET(0, EPRX_NAK);
    }
    USBD_EPxCS(0) |= EPxCS_RX_ST | (setup ? EPxCS_SETUP : 0);
    USBD_INTF = INTF_STIF | INTF_DIR;
    USBD_LP_CAN0_RX0_IRQHandler();
    assert(mock_control == FMC_CTL0_LK);
}

static void setup(uint16_t request, uint16_t value, uint16_t index, uint16_t length)
{
    uint8_t bytes[8] = {request >> 8, request, value, value >> 8,
                        index, index >> 8, length, length >> 8};
    receive(bytes, 8, 1);
}

static void transmit(unsigned ep, unsigned length)
{
    assert((USBD_EPxCS(ep) & EPxCS_TX_STA) == EPTX_VALID);
    assert(PMA_WORD(ep * 8 + 2) == length);
    USBD_EP_TX_STAT_SET(ep, EPTX_NAK);
    if (!ep)
    {
        USBD_EP_RX_STAT_SET(0, EPRX_NAK);
    }
    USBD_EPxCS(ep) |= EPxCS_TX_ST;
    USBD_INTF = INTF_STIF | ep;
    USBD_LP_CAN0_RX0_IRQHandler();
    assert((USBD_EPxCS(0) & EPxCS_RX_STA) == EPRX_VALID);
}

static void expect_stall(void)
{
    assert((USBD_EPxCS(0) & EPxCS_TX_STA) == EPTX_STALL);
    assert(!USB_UploadFinished());
}

static void enumerate(void)
{
    const uint8_t *descriptor;
    unsigned report_length = hid_descriptor(0x2200, &descriptor);
    assert(report_length > 0 && report_length <= 64);
    setup(0x8006, 0x0100, 0, 8);
    assert(!USB_Configured() && PMA_WORD(PMA_WORD(0)) == 0x0112);
    transmit(0, 8);
    receive(NULL, 0, 0);
    setup(0x0005, 7, 0, 0);
    assert(USBD_DADDR == DADDR_USBEN);
    transmit(0, 0);
    assert(USBD_DADDR == (DADDR_USBEN | 7));
    setup(0x8006, 0x0100, 0, 18);
    assert(PMA_WORD(PMA_WORD(0) + 12) == 0x0400);
    transmit(0, 18);
    receive(NULL, 0, 0);

    /* A Windows OS string probe can stall before normal enumeration. */
    setup(0x8006, 0x03EE, 0, 255);
    expect_stall();
    static const char product[] = "WM150 HID Bootloader v4";
    setup(0x8006, 0x0302, 0x0409, 255);
    assert(PMA_WORD(PMA_WORD(0)) == 0x0300U + 2 * sizeof(product));
    for (unsigned i = 0; i < sizeof(product) - 1; ++i)
    {
        assert(PMA_WORD(PMA_WORD(0) + 2 * i + 2) == (unsigned)product[i]);
    }
    transmit(0, 2 * sizeof(product));
    receive(NULL, 0, 0);
    setup(0x8006, 0x0200, 0, 255);
    transmit(0, 34);
    receive(NULL, 0, 0);
    setup(0x0009, 0, 0, 0);
    transmit(0, 0);
    assert(!USB_Configured());
    setup(0x0009, 1, 0, 0);
    assert(!USB_Configured());
    transmit(0, 0);
    assert(USB_Configured());
    setup(0x210A, 0x0C03, 0, 0);
    transmit(0, 0);
    setup(0xA102, 3, 0, 1);
    assert(PMA_WORD(PMA_WORD(0)) == 12);
    transmit(0, 1);
    receive(NULL, 0, 0);
    setup(0x8106, 0x2200, 0, report_length);
    transmit(0, report_length);
    receive(NULL, 0, 0);
    setup(0xA101, 0x0103, 0, 8);
    assert(PMA_WORD(PMA_WORD(0)) == 3);
    assert(PMA_WORD(PMA_WORD(0) + 2) == 0);
    assert(PMA_WORD(PMA_WORD(0) + 4) == 0);
    assert(PMA_WORD(PMA_WORD(0) + 6) == 0);
    transmit(0, 8);
    receive(NULL, 0, 0);
}

static void output(const uint8_t *report)
{
    setup(0x2109, 0x0200 | report[0], 0, 64);
    receive(report, 64, 0);
}

static void check_ack(unsigned ep, unsigned kind, unsigned page)
{
    unsigned base = PMA_WORD(8 * ep);
    assert(PMA_WORD(base) == (3U | (kind << 8)));
    assert(PMA_WORD(base + 2) == (page | 0x0400U));
    assert(PMA_WORD(base + 4) == (session & 0xFFFFU));
    assert(PMA_WORD(base + 6) == (session >> 16));
}

static void expect_ack(unsigned kind, unsigned page)
{
    assert((USBD_EPxCS(1) & EPxCS_TX_STA) == EPTX_NAK);
    transmit(0, 0);
    assert(!USB_UploadFinished());
    check_ack(1, kind, page);
    transmit(1, 8);
    assert(USB_UploadFinished() == (kind == FINISH));
}

// -----------------------------------------------------------------------------
// Build reports independently from the firmware parser
// -----------------------------------------------------------------------------

static void make_image(unsigned length, uint32_t crc)
{
    /* CRC fixtures below were computed with zlib.crc32 and a zero CRC field. */
    uint32_t vectors[] = {RAM_END, APP_BASE + 0x115};
    image_size = length;
    for (unsigned i = 0; i < length; ++i)
    {
        image[i] = (uint8_t)(i ^ (i >> 8));
    }
    memcpy(image, vectors, sizeof(vectors));
    memcpy(image + HEADER_OFFSET, "WMF1W150", 8);
    memcpy(image + HEADER_OFFSET + 8, &length, 4);
    memcpy(image + HEADER_OFFSET + 12, &crc, 4);
}

static void command(unsigned opcode)
{
    uint8_t report[64] = {1, opcode, 4, 0};
    memcpy(report + 4, &session, 4);
    memcpy(report + 8, image + HEADER_OFFSET, 16);
    output(report);
}

static void start(void)
{
    ++session;
    command(START);
    expect_ack(START, COMMAND_PAGE);
}

static void chunk(unsigned page, unsigned index)
{
    uint8_t report[64] = {2, page, index, 0};
    unsigned offset = page * PAGE_SIZE + index * CHUNK_SIZE;
    unsigned size = PAGE_SIZE - index * CHUNK_SIZE;
    if (offset < image_size && size > image_size - offset)
    {
        size = image_size - offset;
    }
    report[3] = size < CHUNK_SIZE ? size : CHUNK_SIZE;
    memcpy(report + 4, &session, 4);
    memset(report + 8, 0xFF, CHUNK_SIZE);
    if (offset < image_size)
    {
        memcpy(report + 8, image + offset, report[3]);
    }
    output(report);
}

static void send_prefix(unsigned page, unsigned chunks)
{
    for (unsigned index = 0; index < chunks; ++index)
    {
        chunk(page, index);
        transmit(0, 0);
        assert((USBD_EPxCS(1) & EPxCS_TX_STA) == EPTX_NAK);
    }
}

static void send_page(unsigned page)
{
    unsigned size = image_size - page * PAGE_SIZE;
    unsigned last = size >= PAGE_SIZE ? LAST_CHUNK : (size - 1) / CHUNK_SIZE;
    send_prefix(page, last);
    chunk(page, last);
    expect_ack(PAGE_ACK, page);
    assert(REG32(APP_BASE) == UINT32_MAX && REG32(APP_BASE + 4) == UINT32_MAX);
}

static void check_committed_image(void)
{
    const uint8_t *flash = (const uint8_t *)flash_bank;
    assert(USB_UploadFinished());
    assert(flash_app_valid());
    assert(!memcmp(image, flash, image_size));
    for (unsigned i = image_size; i % PAGE_SIZE; ++i)
    {
        assert(flash[i] == 0xFF);
    }
    for (unsigned i = sizeof(image); i < sizeof(flash_bank); ++i)
    {
        assert(flash[i] == 0x6D);
    }
}

static void finish(void)
{
    command(FINISH);
    expect_ack(FINISH, COMMAND_PAGE);
    check_committed_image();
}

/* Replay fw_update.upload's exact sequence of reads and writes. The trace
 * starts with a little-endian byte count and the expected application.
 * After each SET_REPORT, the firmware decides if an ACK is ready. Its
 * bytes must match the next eight bytes that Python read from the fake. */
static void replay_update(void)
{
#ifdef _WIN32
    assert(_setmode(_fileno(stdin), _O_BINARY) != -1);
#endif
    assert(fread(&image_size, 1, 4, stdin) == 4 && image_size <= sizeof(image));
    assert(fread(image, 1, image_size, stdin) == image_size);

    while (!USB_UploadFinished())
    {
        uint8_t report[64];
        assert(fread(report, 1, sizeof(report), stdin) == sizeof(report));
        output(report);
        transmit(0, 0);
        if ((USBD_EPxCS(1) & EPxCS_TX_STA) == EPTX_VALID)
        {
            uint8_t ack[8];
            assert(fread(ack, 1, sizeof(ack), stdin) == sizeof(ack));
            unsigned base = PMA_WORD(8);
            for (unsigned i = 0; i < sizeof(ack); i += 2)
            {
                assert(PMA_WORD(base + i) == (ack[i] | ((unsigned)ack[i + 1] << 8)));
            }
            transmit(1, sizeof(ack));
        }
    }
    assert(fgetc(stdin) == EOF && !ferror(stdin));
    assert(erases == (image_size + PAGE_SIZE - 1) / PAGE_SIZE);
    check_committed_image();
    printf("PASS  Replayed HID v4 update of %u bytes, %u pages, CRC, readback and settings intact\n",
           image_size, erases);
}

// -----------------------------------------------------------------------------
// Protocol rejection, interrupted uploads, bounds and commit
// -----------------------------------------------------------------------------

static void test_crc_lengths(void)
{
    /* zlib.crc32 fixtures for all four alignments of the last word. */
    const uint32_t checksums[] = {0x156BE20EU, 0x0096200CU, 0xE50A6D58U, 0xC2F7DC4DU};
    uint8_t *flash = (uint8_t *)flash_bank;
    for (unsigned tail = 0; tail < 4; ++tail)
    {
        make_image(1200 + tail, checksums[tail]);
        memcpy(flash, image, image_size);
        flash[image_size] = 0x5A; /* Outside the exact length. */
        assert(flash_app_valid());
        assert(crc_words == image_size / 4 && !(mock_clocks & RCU_CRC));
        flash[image_size - 1] ^= 1;
        assert(!flash_app_valid() && !(mock_clocks & RCU_CRC));
    }
}

static void test_invalid_start(void)
{
    make_image(PAGE_SIZE, 0x0FE345AD);
    chunk(0, 0); /* No START. */
    expect_stall();
    setup(0x2109, 0x0200, 0, 64); /* Legacy v3 output. */
    expect_stall();
    setup(0x2109, 0x0201, 0, 63);
    expect_stall();

    image[HEADER_OFFSET + 4] ^= 1; /* Different board. */
    command(START);
    expect_stall();
    image[HEADER_OFFSET + 4] ^= 1;
    image[HEADER_OFFSET + 11] = 1; /* Declared length exceeds the slot. */
    command(START);
    expect_stall();
    image[HEADER_OFFSET + 11] = 0;

    start();
    send_prefix(0, LAST_CHUNK);
    bus_reset();
    enumerate();
    chunk(0, LAST_CHUNK);
    expect_stall();

    start();
    image[4] &= 0xFE; /* Invalid Thumb vector. */
    send_prefix(0, LAST_CHUNK);
    chunk(0, LAST_CHUNK);
    expect_stall();
    image[4] |= 1;

    start();
    image[HEADER_OFFSET + 12] ^= 1; /* START and page zero disagree. */
    send_prefix(0, LAST_CHUNK);
    chunk(0, LAST_CHUNK);
    expect_stall();
    assert(!erases);
}

static void test_sequence(void)
{
    make_image(1203, 0xC2F7DC4D);
    start();
    uint8_t data[64] = {2, 0, 0, 56};
    memcpy(data + 4, &session, 4);
    memcpy(data + 8, image, 56);
    setup(0x2109, 0x0201, 0, 64); /* Command ID in SETUP, data ID in payload. */
    receive(data, 64, 0);
    expect_stall();

    start();
    uint8_t short_chunk[64] = {2, 0, 0, 55};
    memcpy(short_chunk + 4, &session, 4);
    short_chunk[63] = 0xFF;
    output(short_chunk);
    expect_stall();
    start();
    --session;
    chunk(0, 0); /* Stale session. */
    expect_stall();
    ++session;
    start();
    chunk(0, 1); /* Missing chunk zero. */
    expect_stall();
    start();
    send_prefix(0, 1);
    chunk(0, 0); /* Duplicate chunk. */
    expect_stall();
    start();
    chunk(1, 0); /* Missing page zero. */
    expect_stall();
    assert(!erases);

    start();
    send_page(0);
    setup(0xA101, 0x0103, 0, 8);
    check_ack(0, PAGE_ACK, 0);
    transmit(0, 8);
    receive(NULL, 0, 0);
    chunk(0, 0); /* Duplicate page. */
    expect_stall();

    start();
    send_page(0);
    command(FINISH); /* Truncated exactly at a page boundary. */
    expect_stall();
    assert(!flash_app_valid());
}

static void test_unread_ack(void)
{
    /* The first host exits with page zero acknowledged but still unread. */
    start();
    send_prefix(0, LAST_CHUNK);
    chunk(0, LAST_CHUNK);
    transmit(0, 0);
    assert((USBD_EPxCS(1) & EPxCS_TX_STA) == EPTX_VALID);
    check_ack(1, PAGE_ACK, 0);

    ++session;
    command(START);
    transmit(0, 0);
    check_ack(1, START, COMMAND_PAGE);
    transmit(1, 8);
    assert(!USB_UploadFinished());
    send_page(0);
}

static void test_commit(void)
{
    make_image(1203, 0xC2F7DC4D);
    start();
    send_page(0);
    send_page(1);
    image[HEADER_OFFSET + 12] ^= 1; /* FINISH cannot change the expected CRC. */
    command(FINISH);
    expect_stall();
    image[HEADER_OFFSET + 12] ^= 1;
    assert(REG32(APP_BASE) == UINT32_MAX && REG32(APP_BASE + 4) == UINT32_MAX);

    /* Alter the final byte during transfer, leaving the advertised CRC intact. */
    start();
    send_page(0);
    image[image_size - 1] ^= 1;
    send_page(1);
    image[image_size - 1] ^= 1;
    command(FINISH);
    expect_stall();
    assert(REG32(APP_BASE) == UINT32_MAX && REG32(APP_BASE + 4) == UINT32_MAX);

    for (unsigned offset = 0; offset < 8; offset += 2)
    {
        start();
        send_page(0);
        send_page(1);
        fail_at = APP_BASE + offset;
        command(FINISH);
        expect_stall();
        fail_at = 0;
        assert(!flash_app_valid());
    }

    /* First upload stops one chunk short of an erase page. The next START
     * must discard this partial page even with the same USB connection. */
    start();
    image[512] ^= 1;
    send_prefix(0, LAST_CHUNK);
    image[512] ^= 1;
    unsigned before = erases;
    start();
    send_page(0);
    send_page(1);
    finish();
    assert(erases == before + 2);
    assert(!flash_app_checks_pa8());
    memcpy((uint8_t *)flash_bank + HEADER_OFFSET + 16, "PA8?", 4);
    assert(flash_app_checks_pa8() && !flash_app_valid());
    memcpy((uint8_t *)flash_bank + HEADER_OFFSET + 16, image + HEADER_OFFSET + 16, 4);
    assert(flash_app_valid());
    ((uint8_t *)flash_bank)[image_size - 1] ^= 1;
    assert(!flash_app_valid()); /* Boot must recheck even the odd trailing byte. */
}

static void test_full_slot(void)
{
    assert(APP_END == 0x0801F800U && sizeof(image) == 90U * PAGE_SIZE);
    assert(!flash_begin(sizeof(image) + 1U, 0));
    make_image(sizeof(image), 0x56111749);
    unsigned pages = sizeof(image) / PAGE_SIZE;
    for (unsigned pass = 0; pass < 2; ++pass)
    {
        unsigned before = erases;
        start();
        for (unsigned page = 0; page < pages; ++page)
        {
            send_page(page);
        }
        assert(erases == before + pages && !flash_app_valid());
        if (pass == 0)
        {
            chunk(pages, 0); /* An extra page would cross APP_END. */
            expect_stall();
            assert(erases == before + pages && !flash_app_valid());
        }
    }
    finish();
}

static void test_beeps(void)
{
    beep_init();
#if WM_BOOT_BEEPS
    advance_beep(0, 1, 1);
    USB_Init();
    bus_reset();
    enumerate();
    make_image(PAGE_SIZE, 0x0FE345AD);
    image[HEADER_OFFSET + 4] ^= 1;
    command(START);
    expect_stall();
    image[HEADER_OFFSET + 4] ^= 1;
    advance_beep(199, 1, 1); /* Includes the timer wrap. */
    advance_beep(1, 0, 0);
    advance_beep(50, 0, 0);

    start();
    advance_beep(0, 1, 1);
    send_page(0);
    fail_at = APP_BASE;
    command(FINISH);
    expect_stall();
    fail_at = 0;
    advance_beep(200, 0, 0); /* No success tone for a failed commit. */
    USB_Shutdown();
    beep_shutdown();

    /* The host can receive every ACK, including FINISH, during entry.
     * The queued start and success tones must still be distinct. */
    beep_init();
    USB_Init();
    bus_reset();
    enumerate();
    start();
    send_page(0);
    finish();
    assert(USB_UploadFinished());
    advance_beep(200, 1, 0);
    advance_beep(49, 1, 0);
    advance_beep(1, 1, 1);
    advance_beep(200, 1, 0);
    advance_beep(50, 1, 1);
    advance_beep(199, 1, 1);
    advance_beep(1, 0, 0);
    USB_Shutdown();
    beep_shutdown();
    beep_init();
    beep_shutdown();
    assert(!tone);
    puts("PASS  HID entry, accepted START, verified FINISH and queued 200 ms beeps");
#else
    beep_request();
    assert(!beep_poll());
    beep_shutdown();
    puts("PASS  silent bootloader");
#endif
}

int main(int argc, char **argv)
{
    assert(argc == 1 || (argc == 2 && strcmp(argv[1], "--replay") == 0));
    /* Under the WM150 voltage scale, 9892 maps to 1999 mV and 9893 to
     * exactly 2000 mV. Check the entire range of 64-sample sums. */
    for (uint32_t sum = 0; sum <= 4095U * WM_BOOT_ADC_SAMPLES; ++sum)
    {
        assert(board_usb_powered(sum) == (sum < 9893U));
    }
    assert(USB_ENUMERATION_MS == 10000U);
    test_crc_lengths();
    memset(flash_bank, 0xFF, sizeof(image));
    memset((uint8_t *)flash_bank + sizeof(image), 0x6D, 2 * PAGE_SIZE);
    USB_Init();
    bus_reset();
    assert(!flash_app_valid());
    enumerate();
    if (argc == 2)
    {
        replay_update();
        USB_Shutdown();
        return 0;
    }
    test_invalid_start();
    test_sequence();
    test_unread_ack();
    test_commit();
    USB_Shutdown();
    USB_Init();
    bus_reset();
    enumerate();
    test_full_slot();
    USB_Shutdown();
    test_beeps();
    puts("PASS  2 V cutoff, enumeration, HID v4 restart and sequencing, flash bounds, hardware CRC model and commit");
    return 0;
}
