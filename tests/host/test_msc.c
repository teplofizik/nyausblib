/*
 * nyausb host tests: MSC (Bulk-Only Transport + SCSI subset).
 */
#include <string.h>

#include "nyausb/nyausb.h"
#include "mock_backend.h"
#include "vhost.h"
#include "test_harness.h"

#define RT_STD_DEV_IN ((uint8_t)0x80u)
#define RT_STD_DEV_OUT ((uint8_t)0x00u)
#define RT_STD_IF_IN ((uint8_t)0x81u)
#define RT_STD_EP_OUT ((uint8_t)0x02u)
#define RT_CLASS_IF_IN ((uint8_t)0xA1u)
#define RT_CLASS_IF_OUT ((uint8_t)0x21u)

#define MSC_REQ_GET_MAX_LUN 0xFEu
#define MSC_REQ_BULK_RESET 0xFFu

#define MSC_BLOCKS 4u
#define MSC_BLOCK_SIZE 512u
#define USB_IN 0x80u

typedef struct msc_fixture {
    mock_backend_t mock;
    nyausb_device_t dev;
    nyausb_msc_t msc;
    nyausb_function_t *fns[1];
    nyausb_device_config_t cfg;

    uint8_t disk[MSC_BLOCKS][MSC_BLOCK_SIZE];
    uint32_t read_calls;
    uint32_t write_calls;
    uint32_t flush_calls;
    bool ready;
    bool allow_write;
} msc_fixture_t;

static nyausb_rom_t rom_str(const char *s)
{
    return nyausb_rom_ram(s, (uint16_t)strlen(s));
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static bool disk_ready(void *user)
{
    msc_fixture_t *f = (msc_fixture_t *)user;
    return f->ready;
}

static bool disk_read(void *user, uint32_t lba, uint16_t offset, void *buf,
                      uint16_t len)
{
    msc_fixture_t *f = (msc_fixture_t *)user;

    if (lba >= MSC_BLOCKS || (uint32_t)offset + len > MSC_BLOCK_SIZE) {
        return false;
    }
    memcpy(buf, &f->disk[lba][offset], len);
    f->read_calls++;
    return true;
}

static bool disk_write(void *user, uint32_t lba, uint16_t offset,
                       const void *buf, uint16_t len)
{
    msc_fixture_t *f = (msc_fixture_t *)user;

    if (!f->allow_write || lba >= MSC_BLOCKS ||
        (uint32_t)offset + len > MSC_BLOCK_SIZE) {
        return false;
    }
    memcpy(&f->disk[lba][offset], buf, len);
    f->write_calls++;
    return true;
}

static void disk_flush(void *user)
{
    msc_fixture_t *f = (msc_fixture_t *)user;
    f->flush_calls++;
}

static nyausb_device_config_t make_config(void)
{
    nyausb_device_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.vid = 0x1209u;
    cfg.pid = 0x0005u;
    cfg.bcd_device = 0x0100u;
    cfg.max_power = 50u;
    cfg.manufacturer = rom_str("TestMfg");
    cfg.product = rom_str("MSC Test");
    cfg.serial = rom_str("MSC42");
    cfg.configuration = rom_str("Default");
    return cfg;
}

static void fixture_init_with(msc_fixture_t *f, bool allow_write,
                              bool with_iface_string)
{
    nyausb_msc_config_t mc;
    nyausb_msc_callbacks_t cb;
    unsigned int i;
    unsigned int j;

    memset(f, 0, sizeof(*f));
    f->ready = true;
    f->allow_write = allow_write;
    for (i = 0u; i < MSC_BLOCKS; i++) {
        for (j = 0u; j < MSC_BLOCK_SIZE; j++) {
            f->disk[i][j] = (uint8_t)((i * 37u + j * 3u + 0x10u) & 0xFFu);
        }
    }
    mock_backend_init(&f->mock);
    memset(&mc, 0, sizeof(mc));
    mc.block_count = MSC_BLOCKS;
    mc.block_size = MSC_BLOCK_SIZE;
    mc.vendor = rom_str("NyaUSB");
    mc.product = rom_str("NyaUSB RAM Disk");
    mc.revision = rom_str("1.0");
    if (with_iface_string) {
        mc.interface_string = rom_str("MSC Disk");
    }
    memset(&cb, 0, sizeof(cb));
    cb.ready = disk_ready;
    cb.read = disk_read;
    cb.write = allow_write ? disk_write : NULL;
    cb.flush = disk_flush;
    nyausb_msc_init(&f->msc, f, &mc, &cb);
    f->fns[0] = &f->msc.function;
    f->cfg = make_config();
    CHECK_EQ(NYAUSB_OK,
             nyausb_init(&f->dev, &f->mock.backend, &f->cfg, f->fns, 1u));
    CHECK_EQ(NYAUSB_OK, nyausb_set_connected(&f->dev, true));
}

static void fixture_init(msc_fixture_t *f)
{
    fixture_init_with(f, true, false);
}

static void fixture_deinit(msc_fixture_t *f)
{
    nyausb_deinit(&f->dev);
    CHECK_EQ(0u, f->mock.event_overflow);
}

static void enumerate_configured(msc_fixture_t *f)
{
    vhost_result_t r;

    vhost_reset(&f->dev, &f->mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0100u, 0u, 18u, NULL, 0u,
                           &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_ADDRESS, 9u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f->dev, &f->mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_is_configured(&f->dev));
    CHECK(nyausb_msc_is_configured(&f->msc));
}

static void send_cbw(msc_fixture_t *f, uint32_t tag, uint32_t data_len,
                     bool dir_in, uint8_t lun, const uint8_t *cdb,
                     uint8_t cdb_len)
{
    uint8_t cbw[31];
    uint16_t transferred = 0u;

    memset(cbw, 0, sizeof(cbw));
    put_le32(&cbw[0], 0x43425355u); /* USBC */
    put_le32(&cbw[4], tag);
    put_le32(&cbw[8], data_len);
    cbw[12] = dir_in ? 0x80u : 0x00u;
    cbw[13] = lun & 0x0Fu;
    cbw[14] = cdb_len & 0x1Fu;
    if (cdb_len > 0u) {
        uint8_t n = (cdb_len > 16u) ? 16u : cdb_len;
        memcpy(&cbw[15], cdb, n);
    }
    CHECK(vhost_ep_out(&f->dev, &f->mock, 0x01u, cbw, sizeof(cbw),
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(31u, transferred);
}

static void read_in_packet(msc_fixture_t *f, uint8_t *buf, uint16_t cap,
                           uint16_t *transferred)
{
    CHECK(vhost_ep_in(&f->dev, &f->mock, 0x81u, buf, cap, NYAUSB_XFER_OK,
                      transferred));
}

static void expect_csw(msc_fixture_t *f, uint32_t tag, uint8_t status,
                       uint32_t residue)
{
    uint8_t csw[13];
    uint16_t transferred = 0u;

    read_in_packet(f, csw, (uint16_t)sizeof(csw), &transferred);
    CHECK_EQ(13u, transferred);
    CHECK_EQ(0x55u, csw[0]);
    CHECK_EQ(0x53u, csw[1]);
    CHECK_EQ(0x42u, csw[2]);
    CHECK_EQ(0x53u, csw[3]);
    CHECK_EQ(tag, get_le32(&csw[4]));
    CHECK_EQ(residue, get_le32(&csw[8]));
    CHECK_EQ(status, csw[12]);
}

static void command_no_data(msc_fixture_t *f, uint32_t tag,
                            const uint8_t *cdb, uint8_t cdb_len,
                            uint8_t status)
{
    send_cbw(f, tag, 0u, false, 0u, cdb, cdb_len);
    expect_csw(f, tag, status, 0u);
}

static uint16_t command_in(msc_fixture_t *f, uint32_t tag,
                           const uint8_t *cdb, uint8_t cdb_len,
                           uint8_t *out, uint16_t max_len, uint8_t status,
                           uint32_t residue)
{
    uint16_t total = 0u;

    send_cbw(f, tag, max_len, true, 0u, cdb, cdb_len);
    for (;;) {
        uint16_t n = 0u;
        read_in_packet(f, out + total, (uint16_t)(max_len - total), &n);
        total = (uint16_t)(total + n);
        if (n < 64u || total >= max_len) {
            break;
        }
    }
    expect_csw(f, tag, status, residue);
    return total;
}

static uint16_t get_sense(msc_fixture_t *f, uint32_t tag, uint8_t want_key,
                          uint8_t want_asc)
{
    uint8_t cdb[6] = {0x03u, 0u, 0u, 0u, 18u, 0u};
    uint8_t sense[18];
    uint16_t n;

    n = command_in(f, tag, cdb, 6u, sense, 18u, 0u, 0u);
    CHECK_EQ(18u, n);
    CHECK_EQ(0x70u, sense[0]);
    CHECK_EQ(want_key, sense[2]);
    CHECK_EQ(want_asc, sense[12]);
    return n;
}

static void test_msc_descriptors_and_control(void)
{
    msc_fixture_t f;
    vhost_result_t r;
    uint8_t cdb[6] = {0x00u, 0u, 0u, 0u, 0u, 0u};

    fixture_init_with(&f, true, true);
    CHECK(!nyausb_msc_is_configured(&f.msc));
    CHECK_EQ(5u, f.msc.interface_string_index);

    vhost_reset(&f.dev, &f.mock);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0200u, 0u, 255u, NULL,
                           0u, &r));
    /* cfg 9 + interface 9 + bulk IN 7 + bulk OUT 7 */
    CHECK_EQ(32u, r.length);
    CHECK_EQ(32u, r.data[2]);
    CHECK_EQ(0u, r.data[3]);
    CHECK_EQ(1u, r.data[4]);

    CHECK_EQ(9u, r.data[9]);
    CHECK_EQ(NYAUSB_DESC_INTERFACE, r.data[10]);
    CHECK_EQ(0u, r.data[11]);
    CHECK_EQ(0u, r.data[12]);
    CHECK_EQ(2u, r.data[13]);
    CHECK_EQ(NYAUSB_MSC_CLASS, r.data[14]);
    CHECK_EQ(NYAUSB_MSC_SUBCLASS_SCSI, r.data[15]);
    CHECK_EQ(NYAUSB_MSC_PROTOCOL_BOT, r.data[16]);
    CHECK_EQ(5u, r.data[17]);

    CHECK_EQ(7u, r.data[18]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[19]);
    CHECK_EQ(0x81u, r.data[20]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[21]);
    CHECK_EQ(64u, r.data[22]);
    CHECK_EQ(0u, r.data[23]);
    CHECK_EQ(0u, r.data[24]);

    CHECK_EQ(7u, r.data[25]);
    CHECK_EQ(NYAUSB_DESC_ENDPOINT, r.data[26]);
    CHECK_EQ(0x01u, r.data[27]);
    CHECK_EQ(NYAUSB_EP_TYPE_BULK, r.data[28]);
    CHECK_EQ(64u, r.data[29]);
    CHECK_EQ(0u, r.data[30]);
    CHECK_EQ(0u, r.data[31]);

    CHECK_EQ(0x81u, nyausb_ep_address(f.msc.ep_in));
    CHECK_EQ(0x01u, nyausb_ep_address(f.msc.ep_out));

    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_IN,
                           NYAUSB_REQ_GET_DESCRIPTOR, 0x0305u, 0x0409u, 255u,
                           NULL, 0u, &r));
    CHECK_EQ(18u, r.length);
    CHECK_EQ('M', r.data[2]);
    CHECK_EQ('S', r.data[4]);
    CHECK_EQ('C', r.data[6]);

    /* Class requests: GET_MAX_LUN and bulk-only reset. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
                           MSC_REQ_GET_MAX_LUN, 0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(1u, r.length);
    CHECK_EQ(0u, r.data[0]);
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
                           MSC_REQ_GET_MAX_LUN, 0u, 1u, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           MSC_REQ_GET_MAX_LUN, 0u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
                           MSC_REQ_GET_MAX_LUN, 1u, 0u, 1u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_IN,
                           MSC_REQ_GET_MAX_LUN, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(NYAUSB_ERR_STALL,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           MSC_REQ_BULK_RESET, 0u, 0u, 1u, NULL, 0u, &r));

    enumerate_configured(&f);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->enabled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(64u, mock_ep(&f.mock, 0x01u)->len);
    CHECK(f.msc.out_busy != 0u);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->busy);

    /* BOT reset class request keeps/re-arms the CBW read. */
    send_cbw(&f, 0x1111u, 0u, false, 0u, cdb, 6u);
    expect_csw(&f, 0x1111u, 0u, 0u);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           MSC_REQ_BULK_RESET, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->stalled);

    /* Deconfigure disarms the CBW read; reconfigure re-arms it. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 0u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(!nyausb_msc_is_configured(&f.msc));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_DEV_OUT,
                           NYAUSB_REQ_SET_CONFIGURATION, 1u, 0u, 0u, NULL, 0u,
                           &r));
    CHECK(nyausb_msc_is_configured(&f.msc));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    fixture_deinit(&f);
}

static void test_msc_inquiry_capacity_and_mode(void)
{
    msc_fixture_t f;
    uint8_t cdb[12];
    uint8_t data[64];
    uint16_t n;

    fixture_init(&f);
    enumerate_configured(&f);

    /* TEST UNIT READY. */
    memset(cdb, 0, sizeof(cdb));
    command_no_data(&f, 0x101u, cdb, 6u, 0u);

    /* Standard INQUIRY (36 bytes). */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x12u;
    cdb[4] = 36u;
    n = command_in(&f, 0x102u, cdb, 6u, data, 36u, 0u, 0u);
    CHECK_EQ(36u, n);
    CHECK_EQ(0u, data[0]);
    CHECK_EQ(0u, data[1]);
    CHECK_EQ(4u, data[2]);
    CHECK_EQ(2u, data[3]);
    CHECK_EQ(31u, data[4]);
    CHECK_MEM("NyaUSB  ", &data[8], 8u);
    CHECK_MEM("NyaUSB RAM Disk ", &data[16], 16u);
    CHECK_MEM("1.0 ", &data[32], 4u);

    /* Short INQUIRY (8 bytes) and over-long wLength (residue 28). */
    cdb[4] = 8u;
    n = command_in(&f, 0x103u, cdb, 6u, data, 8u, 0u, 0u);
    CHECK_EQ(8u, n);
    CHECK_EQ(0u, data[0]);
    CHECK_EQ(4u, data[2]);
    CHECK_EQ(31u, data[4]);
    CHECK_EQ(0u, data[5]);

    cdb[4] = 64u;
    n = command_in(&f, 0x104u, cdb, 6u, data, 64u, 0u, 28u);
    CHECK_EQ(36u, n);
    CHECK_EQ(4u, data[2]);

    /* VPD page 0 (supported pages): 5 bytes. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x12u;
    cdb[1] = 1u;
    cdb[2] = 0u;
    cdb[4] = 5u;
    n = command_in(&f, 0x105u, cdb, 6u, data, 5u, 0u, 0u);
    CHECK_EQ(5u, n);
    CHECK_EQ(0u, data[1]);
    CHECK_EQ(0u, data[2]);
    CHECK_EQ(1u, data[3]);
    CHECK_EQ(0u, data[4]);

    /* Unsupported VPD page with no data stage -> CHECK CONDITION. */
    cdb[2] = 0x80u;
    command_no_data(&f, 0x106u, cdb, 6u, 1u);
    get_sense(&f, 0x107u, 0x05u, 0x24u);
    get_sense(&f, 0x108u, 0x00u, 0x00u); /* sense cleared after REQUEST SENSE */

    /* READ CAPACITY(10). */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x25u;
    n = command_in(&f, 0x109u, cdb, 10u, data, 8u, 0u, 0u);
    CHECK_EQ(8u, n);
    CHECK_EQ(MSC_BLOCKS - 1u, get_be32(&data[0]));
    CHECK_EQ(MSC_BLOCK_SIZE, get_be32(&data[4]));

    /* READ FORMAT CAPACITIES. */
    cdb[0] = 0x23u;
    n = command_in(&f, 0x10Au, cdb, 10u, data, 12u, 0u, 0u);
    CHECK_EQ(12u, n);
    CHECK_EQ(8u, data[2]);
    CHECK_EQ(MSC_BLOCKS, get_be32(&data[4]));
    CHECK_EQ(2u, data[8]);

    /* MODE SENSE(6) and MODE SENSE(10). */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x1Au;
    cdb[2] = 0x3Fu;
    cdb[4] = 4u;
    n = command_in(&f, 0x10Bu, cdb, 6u, data, 4u, 0u, 0u);
    CHECK_EQ(4u, n);
    CHECK_EQ(3u, data[0]);
    CHECK_EQ(0u, data[1]);

    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x5Au;
    cdb[8] = 8u;
    n = command_in(&f, 0x10Cu, cdb, 10u, data, 8u, 0u, 0u);
    CHECK_EQ(8u, n);
    CHECK_EQ(6u, data[1]);

    /* REPORT LUNS. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xA0u;
    cdb[6] = 16u;
    n = command_in(&f, 0x10Du, cdb, 12u, data, 16u, 0u, 0u);
    CHECK_EQ(16u, n);
    CHECK_EQ(8u, get_be32(&data[0]));
    CHECK_EQ(0u, get_be32(&data[8]));

    /* START STOP UNIT / PREVENT ALLOW / VERIFY / SYNCHRONIZE CACHE. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x1Bu;
    command_no_data(&f, 0x10Eu, cdb, 6u, 0u);
    cdb[0] = 0x1Eu;
    command_no_data(&f, 0x10Fu, cdb, 6u, 0u);
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x2Fu;
    command_no_data(&f, 0x110u, cdb, 10u, 0u);
    cdb[0] = 0x35u;
    command_no_data(&f, 0x111u, cdb, 10u, 0u);
    CHECK_EQ(1u, f.flush_calls);

    /* Media not ready -> CHECK CONDITION / NOT READY. */
    f.ready = false;
    {
        uint8_t tur[6] = {0u, 0u, 0u, 0u, 0u, 0u};
        command_no_data(&f, 0x113u, tur, 6u, 1u);
        get_sense(&f, 0x114u, 0x02u, 0x3Au);
    }
    f.ready = true;

    /* Unsupported command -> ILLEGAL REQUEST / INVALID COMMAND. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0xFFu;
    command_no_data(&f, 0x115u, cdb, 6u, 1u);
    get_sense(&f, 0x116u, 0x05u, 0x20u);

    /* Unsupported LUN -> CHECK CONDITION / LUN NOT SUPPORTED. */
    send_cbw(&f, 0x117u, 0u, false, 1u, cdb, 6u);
    expect_csw(&f, 0x117u, 1u, 0u);
    get_sense(&f, 0x118u, 0x05u, 0x25u);

    fixture_deinit(&f);
}

static void test_msc_read_write(void)
{
    msc_fixture_t f;
    uint8_t cdb[10];
    uint8_t buf[1024];
    uint8_t out[1024];
    uint16_t n;
    uint16_t transferred;
    unsigned int i;

    fixture_init(&f);
    enumerate_configured(&f);

    /* READ(10) two blocks = 1024 bytes, 16 bulk IN packets. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x28u;
    put_be32(&cdb[2], 1u);
    cdb[7] = 0u;
    cdb[8] = 2u;
    send_cbw(&f, 0x201u, 1024u, true, 0u, cdb, 10u);
    for (i = 0u; i < 16u; i++) {
        n = 0u;
        read_in_packet(&f, &buf[i * 64u], 64u, &n);
        CHECK_EQ(64u, n);
    }
    expect_csw(&f, 0x201u, 0u, 0u);
    CHECK_MEM(&f.disk[1][0], &buf[0], 512u);
    CHECK_MEM(&f.disk[2][0], &buf[512], 512u);
    CHECK(f.read_calls > 0u);

    /* READ(10) one block, host asks 64 bytes (exact packet, no ZLP). */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x28u;
    put_be32(&cdb[2], 2u);
    cdb[8] = 1u;
    send_cbw(&f, 0x202u, 64u, true, 0u, cdb, 10u);
    read_in_packet(&f, buf, 64u, &n);
    CHECK_EQ(64u, n);
    CHECK_MEM(&f.disk[2][0], buf, 64u);
    expect_csw(&f, 0x202u, 0u, 0u);

    /* READ(10) host asks more than one block: 512 bytes then ZLP, residue 512. */
    send_cbw(&f, 0x203u, 1024u, true, 0u, cdb, 10u);
    for (i = 0u; i < 8u; i++) {
        read_in_packet(&f, &buf[i * 64u], 64u, &n);
        CHECK_EQ(64u, n);
    }
    CHECK_MEM(&f.disk[2][0], buf, 512u);
    read_in_packet(&f, buf, 64u, &n);
    CHECK_EQ(0u, n); /* terminating ZLP */
    expect_csw(&f, 0x203u, 0u, 512u);

    /* WRITE(10) two blocks = 16 OUT packets. */
    for (i = 0u; i < 1024u; i++) {
        out[i] = (uint8_t)((i * 5u + 0xA5u) & 0xFFu);
    }
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x2Au;
    put_be32(&cdb[2], 1u);
    cdb[7] = 0u;
    cdb[8] = 2u;
    send_cbw(&f, 0x204u, 1024u, false, 0u, cdb, 10u);
    for (i = 0u; i < 16u; i++) {
        CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, &out[i * 64u], 64u,
                           NYAUSB_XFER_OK, &transferred));
        CHECK_EQ(64u, transferred);
    }
    expect_csw(&f, 0x204u, 0u, 0u);
    CHECK_MEM(&out[0], &f.disk[1][0], 512u);
    CHECK_MEM(&out[512], &f.disk[2][0], 512u);
    CHECK(f.write_calls > 0u);

    /* READ(10) returns the written data. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x28u;
    put_be32(&cdb[2], 1u);
    cdb[8] = 2u;
    send_cbw(&f, 0x205u, 1024u, true, 0u, cdb, 10u);
    for (i = 0u; i < 16u; i++) {
        read_in_packet(&f, &buf[i * 64u], 64u, &n);
        CHECK_EQ(64u, n);
    }
    expect_csw(&f, 0x205u, 0u, 0u);
    CHECK_MEM(out, buf, 1024u);

    /* READ(10) LBA out of range: ZLP data stage, failed CSW, sense. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x28u;
    put_be32(&cdb[2], 100u);
    cdb[8] = 1u;
    send_cbw(&f, 0x206u, 512u, true, 0u, cdb, 10u);
    read_in_packet(&f, buf, 64u, &n);
    CHECK_EQ(0u, n);
    expect_csw(&f, 0x206u, 1u, 512u);
    get_sense(&f, 0x207u, 0x05u, 0x21u);

    /* WRITE(10) LBA out of range: data is drained, CSW failed. */
    cdb[0] = 0x2Au;
    send_cbw(&f, 0x208u, 512u, false, 0u, cdb, 10u);
    for (i = 0u; i < 8u; i++) {
        CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, &out[i * 64u], 64u,
                           NYAUSB_XFER_OK, &transferred));
    }
    expect_csw(&f, 0x208u, 1u, 0u);
    get_sense(&f, 0x209u, 0x05u, 0x21u);

    fixture_deinit(&f);
}

static void test_msc_write_protect_and_invalid_cbw(void)
{
    msc_fixture_t f;
    vhost_result_t r;
    uint8_t cdb[10];
    uint8_t data[512];
    uint8_t bad_cbw[31];
    uint16_t n;
    uint16_t transferred;
    unsigned int i;

    fixture_init_with(&f, false, false);
    enumerate_configured(&f);

    /* Read-only device: WRITE(10) drains data then fails with DATA PROTECT. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x2Au;
    put_be32(&cdb[2], 0u);
    cdb[8] = 1u;
    memset(data, 0x5Au, sizeof(data));
    send_cbw(&f, 0x301u, 512u, false, 0u, cdb, 10u);
    for (i = 0u; i < 8u; i++) {
        CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, &data[i * 64u], 64u,
                           NYAUSB_XFER_OK, &transferred));
    }
    expect_csw(&f, 0x301u, 1u, 0u);
    get_sense(&f, 0x302u, 0x07u, 0x27u);
    CHECK_EQ(0u, f.write_calls);

    /* Invalid CBW signature stalls both bulk endpoints. */
    memset(bad_cbw, 0, sizeof(bad_cbw));
    put_le32(&bad_cbw[0], 0xDEADBEEFu);
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bad_cbw, 31u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);

    /* Clear halt on both endpoints restores the BOT state machine. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x81u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x01u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);

    memset(cdb, 0, sizeof(cdb)); /* TUR */
    command_no_data(&f, 0x303u, cdb, 6u, 0u);

    /* Short CBW (not 31 bytes) stalls; class reset recovers. */
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bad_cbw, 8u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_CLASS_IF_OUT,
                           MSC_REQ_BULK_RESET, 0u, 0u, 0u, NULL, 0u, &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    command_no_data(&f, 0x304u, cdb, 6u, 0u);

    /* CBW with bCBWCBLength = 0 stalls; recover via clear halt. */
    memset(bad_cbw, 0, sizeof(bad_cbw));
    put_le32(&bad_cbw[0], 0x43425355u);
    bad_cbw[14] = 0u;
    CHECK(vhost_ep_out(&f.dev, &f.mock, 0x01u, bad_cbw, 31u,
                       NYAUSB_XFER_OK, &transferred));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x81u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x01u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x81u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    command_no_data(&f, 0x305u, cdb, 6u, 0u);

    /* EP halt/clear during CBW phase re-arms the OUT read. */
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_SET_FEATURE, 0u, 0x01u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->busy);
    CHECK_EQ(NYAUSB_OK,
             vhost_control(&f.dev, &f.mock, RT_STD_EP_OUT,
                           NYAUSB_REQ_CLEAR_FEATURE, 0u, 0x01u, 0u, NULL, 0u,
                           &r));
    CHECK_EQ(0u, mock_ep(&f.mock, 0x01u)->stalled);
    CHECK_EQ(1u, mock_ep(&f.mock, 0x01u)->busy);
    command_no_data(&f, 0x306u, cdb, 6u, 0u);

    /* READ(10) still works after recovery. */
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x28u;
    put_be32(&cdb[2], 0u);
    cdb[8] = 1u;
    send_cbw(&f, 0x307u, 64u, true, 0u, cdb, 10u);
    read_in_packet(&f, data, 64u, &n);
    CHECK_EQ(64u, n);
    CHECK_MEM(&f.disk[0][0], data, 64u);
    expect_csw(&f, 0x307u, 0u, 0u);

    fixture_deinit(&f);
}

int main(void)
{
    RUN_TEST(test_msc_descriptors_and_control);
    RUN_TEST(test_msc_inquiry_capacity_and_mode);
    RUN_TEST(test_msc_read_write);
    RUN_TEST(test_msc_write_protect_and_invalid_cbw);

    printf("\n%d failure(s)\n", g_failures);
    return (g_failures == 0) ? 0 : 1;
}
