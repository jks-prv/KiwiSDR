/*
--------------------------------------------------------------------------------
This library is free software; you can redistribute it and/or
modify it under the terms of the GNU Library General Public
License as published by the Free Software Foundation; either
version 2 of the License, or (at your option) any later version.
This library is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
Library General Public License for more details.
You should have received a copy of the GNU Library General Public
License along with this library; if not, write to the
Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
Boston, MA  02110-1301, USA.
--------------------------------------------------------------------------------
*/

// Copyright (c) 2015-2026 John Seamons, ZL4VO/KF6VO

#include "types.h"
#include "config.h"
#include "kiwi.h"
#include "clk.h"
#include "mem.h"
#include "misc.h"
#include "web.h"
#include "peri.h"
#include "spi.h"
#include "spi_dev.h"
#include "spi_pio.h"
#include "gps.h"
#include "coroutines.h"
#include "debug.h"
#include "fpga.h"
#include "leds.h"

#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <ctype.h>

u2_t ctrl_get()
{
	SPI_MISO *ctrl = get_misc_miso(MISO_CTRL);
        if (!ctrl) panic("ctrl_get");
        spi_get_noduplex(CmdCtrlGet, ctrl, sizeof(ctrl->word[0]));
        u2_t rv = ctrl->word[0];
	release_misc_miso(MISO_CTRL);
	return rv;
}

static void stat_dump(const char *id)
{
    u2_t ctrl = ctrl_get();
    stat_reg_t stat = stat_get();
    printf("%s ctrl=0x%04x %4s|%3s|%5s stat=0x%04x %s\n", id,
        ctrl,
        (ctrl & CTRL_SER_LE_CSN)? "READ" : "",
        (ctrl & CTRL_SER_CLK)?    "CLK" : "",
        (ctrl & CTRL_SER_DATA)?   "SHIFT" : "",
        stat.word,
        (stat.word & STAT_DNA_DATA)? "D1" : "D0"
    );
}

// NB: the eCPU maintains a latched shadow value of SET_CTRL[]
// This means if a bit is given in the set parameter it persists until given in the clr parameter.
// But it doesn't have to be given in subsequent set parameters to persist due to the latching.
void ctrl_clr_set(u2_t clr, u2_t set)
{
    if (!kiwi.hw) {
        printf("ctrl_clr_set: no hw, unexpected call\n");
        return;
    }
	spi_set_noduplex(CmdCtrlClrSet, clr, set);
	//printf("ctrl_clr_set       (0x%04x, 0x%04x) ", clr, set);
	//stat_dump(" SET");
}

void ctrl_positive_pulse(u2_t bits)
{
    //printf("ctrl_positive_pulse 0x%x\n", bits);
	spi_set_noduplex(CmdCtrlClrSet, bits, bits);
	//printf("ctrl_positive_pulse(0x%04x, 0x%04x) ", bits, bits);
	//stat_dump("RISE");
	spi_set_noduplex(CmdCtrlClrSet, bits, 0);
	//printf("ctrl_positive_pulse(0x%04x, 0x%04x) ", bits, 0);
	//stat_dump("FALL");
}

void ctrl_set_ser_dev(u2_t ser_dev)
{
    //printf("ctrl_set_ser_dev 0x%x\n", ser_dev);
    ctrl_clr_set(CTRL_SER_MASK, ser_dev & CTRL_SER_MASK);
}

void ctrl_clr_ser_dev()
{
    //printf("ctrl_clr_ser_dev\n");
    ctrl_clr_set(CTRL_SER_MASK, CTRL_SER_NONE);
}

stat_reg_t stat_get(int which)
{
    if (which == -1) which = 1;
    //real_printf("G-%s ", TaskName()); fflush(stdout);
    SPI_MISO *status = get_misc_miso(MISO_STAT);
        if (!status) panic("stat_get");
        stat_reg_t stat;
        spi_get_noduplex(CmdGetStatus, status, sizeof(stat));
        stat.word = status->word[0];
    release_misc_miso(MISO_STAT);
    //real_printf("R-%s ", TaskName()); fflush(stdout);

    return stat;
}

u2_t getmem(u2_t addr)
{
    if (!kiwi.hw) return 0;
	SPI_MISO *mem = get_misc_miso(MISO_GETMEM);
        if (!mem) panic("getmem");
        memset(mem->word, 0x55, sizeof(mem->word));
        spi_get_noduplex(CmdGetMem, mem, 4, addr);
	release_misc_miso(MISO_GETMEM);
	assert(addr == mem->word[1]);
	
	return mem->word[0];
}

void setmem(u2_t addr, u2_t data)
{
    if (!kiwi.hw) return;
	spi_set_noduplex(CmdSetMem, addr, data);
}

void printmem(const char *str, u2_t addr)
{
	printf("%s %04x: %04x\n", str, addr, (int) getmem(addr));
}

void fpga_panic(int code, const char *s)
{
    lprintf("*** FPGA panic: code=%d %s\n", code, s);
    led_display_fpga_code(code);
}


////////////////////////////////
// FPGA DNA
////////////////////////////////

u64_t fpga_dna()
{
    #define CTRL_DNA_CLK    CTRL_SER_CLK
    #define CTRL_DNA_READ   CTRL_SER_LE_CSN
    #define CTRL_DNA_SHIFT  CTRL_SER_DATA

    ctrl_set_ser_dev(CTRL_SER_DNA);
        ctrl_clr_set(CTRL_DNA_CLK | CTRL_DNA_SHIFT, CTRL_DNA_READ);
        ctrl_positive_pulse(CTRL_DNA_CLK);
        ctrl_clr_set(CTRL_DNA_CLK | CTRL_DNA_READ, CTRL_DNA_SHIFT);
        u64_t dna = 0;
        for (int i=0; i < 64; i++) {
            stat_reg_t stat = stat_get();
            dna = (dna << 1) | ((stat.word & STAT_DNA_DATA)? 1ULL : 0ULL);
            ctrl_positive_pulse(CTRL_DNA_CLK);
        }
        ctrl_clr_set(CTRL_DNA_CLK | CTRL_DNA_READ | CTRL_DNA_SHIFT, 0);
    ctrl_clr_ser_dev();
    return dna;
}


////////////////////////////////
// FPGA init
////////////////////////////////

#define TEST_FLAG_SPI_RFI

bool background_mode = FALSE;

static SPI_MOSI code, zeros;
static SPI_MISO readback;
static u1_t bbuf[2048];
static u2_t code2[4096];

int fpga_init(int check, int fpga_sim_fail) {

    FILE *fp;
    int n, i;

	spi_dev_init(spi_clkg, spi_speed);

    if (fpga_sim_fail) {
        fpga_panic(15, "--fpga_fail test flag");
        return 0;
    }

    #define N_FPGA_RETRY 6
    int retry;
    char *sum;
    bool a50 = (kiwi.a50 == -1)? false : kiwi.a50;
    
    for (retry = 0; retry < N_FPGA_RETRY || spi_test; retry++) {

    //#define TEST_FPGA_RETRY
    #ifdef TEST_FPGA_RETRY
        a50 = (retry < (N_FPGA_RETRY-1))? true:false;
    #endif

    #ifdef TEST_FLAG_SPI_RFI
        if (spi_test) {
            if (retry == 0) real_printf("TEST_FLAG_SPI_RFI..\n");
        } else
    #endif
        {
            // Reset FPGA
            GPIO_WRITE_BIT(FPGA_PGM, 0);	// assert FPGA_PGM LOW
            for (i=0; i < 1*M && GPIO_READ_BIT(FPGA_INIT) == 1; i++)	// wait for FPGA_INIT to acknowledge init process
                ;
            if (i == 1*M) { fpga_panic(1, "FPGA_INIT never went LOW"); return 0; }
            spin_us(100);
            GPIO_WRITE_BIT(FPGA_PGM, 1);	// de-assert FPGA_PGM
            for (i=0; i < 1*M && GPIO_READ_BIT(FPGA_INIT) == 0; i++)	// wait for FPGA_INIT to complete
                ;
            if (i == 1*M) { fpga_panic(2, "FPGA_INIT never went HIGH"); return 0; }
        }

        // FPGA configuration bitstream
        char *file;
        asprintf(&file, "%sKiwiSDR%s.%s.bit", background_mode? "/usr/local/bin/":"", a50? "_a50" : "", kiwi.mode_id);
        sum = non_blocking_cmd_fmt(NULL, "sum %s", file);
        lprintf("FPGA firmware: %s %.5s%s\n", file, kstr_sp(sum), retry? stprintf(" (retry %d)", retry) : "");
        fp = fopen(file, "rb");
        if (!fp) { fpga_panic(3, "fopen config"); return 0; }
        kstr_free(sum);
        kiwi_asfree(file);
    
        // byte-swap config data to match ended-ness of SPI
        while (1) {
    
        #ifdef SPI_8
            n = fread(code.bytes, 1, 2048, fp);
        #endif
        #ifdef SPI_16
            n = fread(bbuf, 1, 2048, fp);
            for (i=0; i < 2048; i += 2) {
                code.bytes[i+0] = bbuf[i+1];
                code.bytes[i+1] = bbuf[i+0];
            }
        #endif
        #ifdef SPI_32
            n = fread(bbuf, 1, 2048, fp);
            for (i=0; i < 2048; i += 4) {
                code.bytes[i+0] = bbuf[i+3];
                code.bytes[i+1] = bbuf[i+2];
                code.bytes[i+2] = bbuf[i+1];
                code.bytes[i+3] = bbuf[i+0];
            }
        #endif
        
        #ifdef TEST_FLAG_SPI_RFI
            if (spi_test) {
                //real_printf("."); fflush(stdout);
                kiwi_usleep(3000);
                if (n <= 0) {
                    rewind(fp);
                    #ifdef CPU_AM5729
                        //real_printf("later SPI2_CH0CONF=0x%08x\n", SPI0_CONF);
                    #endif
                    continue;
                }
            } else
        #endif
            {
                if (n <= 0) break;
            }
            
            #if 0
                static int first;
                if (!first) real_printf("before spi_dev SPI2_CH0CONF=0x%08x SPI2_CH0CTRL=0x%08x\n", SPI0_CONF, SPI0_CTRL);
            #endif
                spi_dev(SPI_FPGA, &code, SPI_B2X(n), &readback, SPI_B2X(n));
            #if 0
                if (!first) real_printf("after spi_dev SPI2_CH0CONF=0x%08x SPI2_CH0CTRL=0x%08x\n", SPI0_CONF, SPI0_CTRL);
                first = 1;
            #endif
    
            #if 0 && defined(TEST_FLAG_SPI_RFI)
                kiwi_exit(0);
            #endif
        }
        
        // keep clocking until config/startup finishes
        spi_dev(SPI_FPGA, &zeros, SPI_B2X(n), &readback, SPI_B2X(n));
    
        fclose(fp);
    
        spin_ms(100);
        if (GPIO_READ_BIT(FPGA_INIT) != 0) {
            break;
        }
    
        a50 = !a50;
    }
    
    if (retry >= N_FPGA_RETRY) {
        kiwi.pcb_fpga_a50 = false;
        fpga_panic(4, "FPGA config CRC error");
        return 0;
    }
    kiwi.pcb_fpga_a50 = a50;

	// download embedded CPU program binary
	char *aout;
	asprintf(&aout, "%sKiwiSDR.%s.aout", background_mode? "/usr/local/bin/":"", kiwi.mode_id);
    sum = non_blocking_cmd_fmt(NULL, "sum %s", aout);
	lprintf("e_cpu firmware: %s %.5s\n", aout, kstr_sp(sum));
    fp = fopen(aout, "rb");
    if (!fp) { fpga_panic(5, "fopen aout"); return 0; }
    kstr_free(sum);


    // download first 2k words via SPI hardware boot (SPIBUF_B limit)
    n = S2B(2048);

    assert(n <= sizeof(code.bytes));
    n = fread(code.msg, 1, n, fp);
    spi_dev(SPI_BOOT, &code, SPI_B2X(n), &readback, SPI_B2X(sizeof(readback.status) + n));
    SPI_MISO *ping = &SPI_SHMEM->pingx_miso;

    #ifdef PLATFORM_beaglebone
        // more favorable timing for kiwi.v:BBB_MISO
        if (spi_mode == -1) {
            spi_mode = kiwi.pcb_has_beads? SPI_MODE_BEADS : SPI_MODE_NO_BEADS;
        }
        for (i = 0; i < 10; i++) {
            spin_ms(100);
            spi_dev_mode(spi_mode);
            spin_ms(100);
            printf("ping..\n");
            memset(ping, 0, sizeof(*ping));
            spi_get_noduplex(CmdPing, ping, 2);
            if (ping->word[0] != 0xcafe) {
                lprintf("FPGA not responding: 0x%04x\n", ping->word[0]);
                evSpi(EC_DUMP, EV_SPILOOP, -1, "main", "dump");
                spi_mode = (spi_mode == SPI_MODE_BEADS)? SPI_MODE_NO_BEADS : SPI_MODE_BEADS;
            } else
                break;
        }
        if (i == 10) { fpga_panic(6, "FPGA not responding to ping1"); return 0; }
    #else
        spin_ms(100);
        printf("ping..\n");
        memset(ping, 0, sizeof(*ping));
        spi_get_noduplex(CmdPing, ping, 2);
        if (ping->word[0] != 0xcafe) {
            lprintf("FPGA not responding: 0x%04x\n", ping->word[0]);
            evSpi(EC_DUMP, EV_SPILOOP, -1, "main", "dump");
            fpga_panic(6, "FPGA not responding to ping1");
            return 0;
        }
    #endif

	// download second 1k words via program command transfers
    // NB: not needed now that SPI buf is same size as eCPU code memory (2k words / 4k bytes)
    /*
    j = n;
    n = fread(code2, 1, 4096-n, fp);
    if (n < 0) panic("fread");
    if (n) {
		printf("load second 1K CPU RAM n=%d(%d) n+2048=%d(%d)\n", n, n/2, n+2048, (n+2048)/2);
		for (i=0; i<n; i+=2) {
			u2_t insn = code2[i/2];
			u4_t addr = j+i;
			spi_set_noduplex(CmdSetMem, insn, addr);
			u2_t readback = getmem(addr);
			if (insn != readback) {
				printf("%04x:%04x:%04x\n", addr, insn, readback);
				readback = getmem(addr+2);
				printf("%04x:%04x:%04x\n", addr+2, insn, readback);
				readback = getmem(addr+4);
				printf("%04x:%04x:%04x\n", addr+4, insn, readback);
				readback = getmem(addr+6);
				printf("%04x:%04x:%04x\n", addr+6, insn, readback);
			}
			assert(insn == readback);
		}
		//printf("\n");
	}
	*/
    fclose(fp);

	printf("ping2..\n");
	spi_get_noduplex(CmdPing2, ping, 2);
	if (ping->word[0] != 0xbabe) {
		lprintf("FPGA not responding: 0x%04x\n", ping->word[0]);
		evSpi(EC_DUMP, EV_SPILOOP, -1, "main", "dump");
        fpga_panic(7, "FPGA not responding to ping2");
        return 0;
	}

	stat_reg_t stat = stat_get();
	//printf("stat.word=0x%04x ovfl=0x%x dna=0x%x unused_inputs=0x%x fpga_id=0x%x stat=0x%x\n",
	//    stat.word, stat.ovfl, stat.dna, stat.unused_inputs, stat.fpga_id, stat.stat);

	if (check && stat.fpga_id != fpga_id) {
		lprintf("FPGA ID %d, expecting %d\n", stat.fpga_id, fpga_id);
		fpga_panic(8, "mismatch");
		return 0;
	}

    spi_dev_init2();
    return 1;
}
