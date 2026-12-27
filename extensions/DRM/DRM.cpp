// Copyright (c) 2017-2025 John Seamons, ZL4VO/KF6VO

#ifdef DRM_SKIP

void DRM_main() {}
bool DRM_vars() { return false; }
bool DRM_enable;

#else

#include "ext.h"	// all calls to the extension interface begin with "ext_", e.g. ext_register()

#include "DRM.h"
#include "DRM_shmem.h"
#include "kiwi.h"
#include "mem.h"
#include "rx_util.h"
#include "cfg.h"

#ifdef DRM
    #include "DRM_main.h"
#else
    static void DRM_loop(int rx_chan) {}
#endif

#ifdef DRM
 #include "DRM.h"
#else
 #define DRM_NREG_CHANS_DEFAULT 3
#endif

#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <math.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>

#ifdef DRM_SHMEM_DISABLE
    static drm_shmem_t drm_shmem;
    drm_shmem_t *drm_shmem_p = &drm_shmem;
#endif


////////////////////////////////
// BEGIN routines called by DRM/dream code
////////////////////////////////

#ifdef DRM_SHMEM_DISABLE
    static u4_t drm_last_start;
    
    void DRM_next_task(const char *id)
    {
        #if 0
            static u4_t epoch;
            if (epoch == 0) epoch = timer_ms();
            static u4_t drm_last_start;
            static const char *last_id;
            u4_t now = timer_ms();
            u4_t t = now - drm_last_start;
            if (t == 0) return;
            if (t > 30) {
                drm_t *drm = &DRM_SHMEM->drm[0];
                iq_buf_t *iq = &RX_SHMEM->iq_buf[drm->rx_chan];
                int rd = pos_wrap_diff(iq->iq_wr_pos, drm->iq_rd_pos, N_DPBUF);
                real_printf("%6.3f %4d %2dr %5dni %5dss %s %s\n",
                    (now - epoch)/1e3, t, rd, drm->no_input, drm->sent_silence, last_id, id);
                //fflush(stdout);
            }
            DRM_yield();
            drm_last_start = timer_ms();
            last_id = id;
        #else
            DRM_yield();
        #endif
    }

    void DRM_yield() { NextTask("drm Y"); }

    void DRM_yield_lower_prio() { TaskSleepReasonUsec("drm YLP", 1000); }
    
    void DRM_run_sleep() { TaskSleepSec(1); }

    void DRM_sleep_ns(u64_t delay_ns)
    {
        u4_t usec = (u4_t) (delay_ns / 1000ULL);
        //real_printf("%d ", usec); fflush(stdout);
        //real_printf("."); fflush(stdout);
        TaskSleepUsec(usec);
    }
#else
    void DRM_next_task(const char *id) { }
    
    void DRM_run_sleep() { sleep(1); }

    void DRM_sleep_ns(u64_t delay_ns)
    {
        timespec delay;
        delay.tv_sec = delay_ns / 1000000000ULL;
        delay.tv_nsec = delay_ns % 1000000000ULL;
        //printf("(%ld,%ld) ", delay.tv_sec, delay.tv_nsec/1000); fflush(stdout);
        nanosleep(&delay, nullptr);
    }

    #ifdef MULTI_CORE
        // Processes run in parallel simultaneously and communicate w/ shmem mechanism.
        // But sleep a little bit to reduce cpu busy looping waiting for updates to shmem.
        // But don't sleep _too_ much else insufficient throughput.
        void DRM_yield() { kiwi_usleep(30000); }
        //void DRM_yield() { kiwi_usleep(10000); }
    
        void DRM_yield_lower_prio() { kiwi_usleep(1000); }
    #else
        // experiment with shmem mechanism on uni-processors
        void DRM_yield() { kiwi_usleep(100); }  // force process switch
    #endif
#endif

int DRM_rx_chan()
{
    drm_t *drm = &DRM_SHMEM->drm[(int) FROM_VOID_PARAM(TaskGetUserParam())];
    return drm->rx_chan;
}

drm_t *DRM_drm_p(int rx_chan)
{
    if (rx_chan == -1) {
        rx_chan = (int) FROM_VOID_PARAM(TaskGetUserParam());
    } else {
        TaskSetUserParam(TO_VOID_PARAM(rx_chan));
    }

    drm_t *drm = &DRM_SHMEM->drm[rx_chan];
    return drm;
}

drm_buf_t *DRM_buf_p()
{
    drm_buf_t *drm_buf = &DRM_SHMEM->drm_buf[(int) FROM_VOID_PARAM(TaskGetUserParam())];
    return drm_buf;
}

// pass msg & data via shared mem buf since DRM_SHMEM might be enabled
void DRM_msg_encoded(drm_msg_e msg_type, const char *cmd, kstr_t *ks)
{
    drm_t *drm = &DRM_SHMEM->drm[(int) FROM_VOID_PARAM(TaskGetUserParam())];
    int slen = strlen(kstr_sp(ks));
    #if 0
        const char *type_s[] = { "stat", "svc", "jour", "slide" };
        printf("DRM: %s sl=%d\n", type_s[msg_type], slen);
    #endif
    if (slen >= L_MSGBUF)
        printf("WARNING DRM_msg_encoded: msg_type=%d len=%d/%d\n", msg_type, slen, L_MSGBUF);
    kiwi_strncpy(drm->msg_cmd[msg_type], cmd, L_MSGCMD);
    kiwi_strncpy(drm->msg_buf[msg_type], kstr_sp(ks), L_MSGBUF);
    drm->msg_tx_seq[msg_type]++;
    DRM_yield();
}

// pass FAC, SDC, MSC data
void DRM_data(u1_t cmd, u1_t *data, u4_t nbuf)
{
    drm_t *drm = &DRM_SHMEM->drm[(int) FROM_VOID_PARAM(TaskGetUserParam())];
    assert(nbuf <= N_DATABUF);
    drm->data_cmd = cmd;
    memcpy(drm->data_buf, data, nbuf);
    drm->data_nbuf = nbuf;
    drm->data_tx_seq++;
    DRM_yield();
}

bool DRM_new_rsci()
{
    drm_t *d = &DRM_SHMEM->drm[(int) FROM_VOID_PARAM(TaskGetUserParam())];
    bool rv = false;
    //printf("DRM_new_rsci() %d:%d\n", d->rsci_rx_seq, d->rsci_tx_seq);
    if (d->rsci_rx_seq != d->rsci_tx_seq) {
        //printf("DRM_new_rsci() %s:%s\n", d->rsci_profile, d->rsci_ip);
        printf("DRM_new_rsci() %c:%s\n", d->rsci_profile, d->rsci_ip);
        rv = true;
        d->rsci_rx_seq = d->rsci_tx_seq;
    }
    return rv;
}


////////////////////////////////
// END routines called by DRM/dream code
////////////////////////////////


static drm_info_t drm_info;

void DRM_close(int rx_chan)
{
    if (rx_chan >= drm_info.drm_max_rx) return;
    drm_t *d = &DRM_SHMEM->drm[rx_chan];
	//rcprintf(rx_chan, "DRM close tid=%d run=%d\n", d->tid, d->run);
    assert(d->init);
    
    #ifdef DRM_SHMEM_DISABLE
        if (d->tid) {
            TaskRemove(d->tid);
            d->tid = 0;
        }
    #else
        d->run = 0;     // stop DRM_loop()
    #endif
}

#ifdef DRM_SHMEM_DISABLE

void drm_task(void *param)
{
    int rx_chan = (int) FROM_VOID_PARAM(param);
	rcprintf(rx_chan, "DRM drm_task calling DRM_loop() rx_chan=%d\n", rx_chan);
    DRM_loop(rx_chan);
    DRM_SHMEM->drm[rx_chan].tid = 0;
}

#endif

static void drm_pushback_file_data(int rx_chan, int instance, int nsamps, TYPECPX *samps)
{
    drm_t *d = &DRM_SHMEM->drm[rx_chan];
    assert(d->init);
    if (!d->test) return;
    static int throttle;
    if ((throttle & 0xf) == 0) {
        int pct = d->tsamp * 100 / ((d->test == 1)? d->info->tsamps1 : d->info->tsamps2);
        ext_send_msg(d->rx_chan, false, "EXT drm_bar_pct=%d", pct);
    }
    throttle++;

    for (int i = 0; i < nsamps; i++) {
        u2_t t;
        if (d->s2p >= ((d->test == 1)? d->info->s2p_end1 : d->info->s2p_end2)) {
            d->s2p = ((d->test == 1)? d->info->s2p_start1 : d->info->s2p_start2);
            d->tsamp = 0;
            ext_send_msg(d->rx_chan, false, "EXT annotate=0");
        }
        t = (u2_t) *d->s2p;
        d->s2p++;
        samps->re = (TYPEREAL) (s4_t) (s2_t) FLIP16(t);
        t = (u2_t) *d->s2p;
        d->s2p++;
        samps->im = (TYPEREAL) (s4_t) (s2_t) FLIP16(t);
        samps++;
        d->tsamp++;
    }
}

bool DRM_msgs(char *msg, int rx_chan)
{
	rcprintf(rx_chan, "DRM enable=%d <%s>\n", DRM_enable, msg);
	if (rx_chan == -1) {
	    printf("DRM rx_chan == -1?\n");
        dump();
	    return true;
	}

    // DRM_SHMEM->drm[] only has drm_max_rx entries.
    // For a higher channel dp is NULL so no command below can read or write past the end of drm[].
    drm_t *dp = (rx_chan < drm_info.drm_max_rx)? &DRM_SHMEM->drm[rx_chan] : NULL;

    if (strcmp(msg, "SET ext_server_init") == 0) {
		ext_send_msg(rx_chan, false, "EXT ready");
		
		// extension notified of rx_chan >= drm_info.drm_max_rx in response to lock_set below
		if (dp) {
		    dp->rsci_profile = 'A';
            dp->rx_chan = rx_chan;	// remember our receiver channel number
        }
        
        return true;
    }

    conn_t *conn;
    if (dp) {
        conn = rx_channels[rx_chan].conn;
        if (conn == NULL) {
            rcprintf(rx_chan, "DRM conn == NULL?\n");
            dump();
            return true;
        }
        rcprintf(rx_chan, "DRM conn=%p isLocal=%d\n", conn, conn->isLocal);
        
        // stop any non-Kiwi API attempts to run DRM if it's disabled and connection is not local
        if (!DRM_enable && conn && !conn->isLocal) {
            rcprintf(rx_chan, "DRM not enabled, kicked!\n");
            ext_kick(rx_chan);
            return true;
        }
    }
	
	#define DRM_HACKED              -2
	#define DRM_MODE_NOT_SUPPORTED  -1
	#define DRM_CONFLICT            0
	#define DRM_OK_LOCKED           1

    if (strcmp(msg, "SET lock_set") == 0) {
        int rv, heavy = 0, preempt = 0;
        int free = rx_chan_free_count(RX_COUNT_ALL, NULL, &heavy, &preempt);
        int inuse = rx_chans - free - preempt;
        int inuse_all = rx_chans - free;
        printf("DRM rx_chans=%d - free=%d - preempt=%d => inuse=%d inuse_all=%d\n",
            rx_chans, free, preempt, inuse, inuse_all);

    //#define DRM_12KHZ_ONLY
    #ifdef DRM_12KHZ_ONLY
        if (snd_rate != SND_RATE_4CH) {
            printf("DRM only works 12 kHz mode configurations currently\n");
            rv = DRM_MODE_NOT_SUPPORTED;
        } else
    #endif
        if (!DRM_enable && !conn->isLocal) {
            rv = DRM_HACKED;    // prevent attempt to bypass the javascript kiwi.is_local check
        } else {
            int prev = is_locked;
            if (is_multi_core) {
                is_locked = (rx_chan < drm_info.drm_max_rx)? 1:0;
                printf("DRM multi-core lock_set: inuse=%d heavy=%d rx_chan=%d drm_max_rx=%d prev_locked=%d => locked=%d\n",
                    inuse, heavy, rx_chan, drm_info.drm_max_rx, prev, is_locked);
            } else {
                // inuse-1 to not count DRM channel
                is_locked = ((inuse-1) <= drm_nreg_chans && heavy == 0 && rx_chan < drm_info.drm_max_rx)? 1:0;
                if (conn->is_locked)
                    printf("DRM conn->is_locked was already set?\n");
                
                // if preemption needs to be used then just kick them all and they'll come back as able
                if (is_locked && preempt) {
                    printf("DRM autorun_kick_all_preemptable\n");
                    rx_autorun_kick_all_preemptable();
                }
                printf("DRM single-core lock_set: inuse=%d(%d) drm_nreg_chans=%d heavy=%d prev_locked=%d => locked=%d\n",
                    inuse, inuse-1, drm_nreg_chans, heavy, prev, is_locked);
            }
            if (is_locked) conn->is_locked = true;
            rv = is_locked? DRM_OK_LOCKED : DRM_CONFLICT;
        }
        
		if (rv == DRM_OK_LOCKED && dp) {
            if (!dp->tid) {
                #ifdef DRM_SHMEM_DISABLE
                    dp->tid = CreateTaskF(drm_task, TO_VOID_PARAM(rx_chan), EXT_PRIORITY, CTF_STACK_LARGE | CTF_RX_CHANNEL | (rx_chan & CTF_CHANNEL));
                #else
                    rcprintf(rx_chan, "DRM ext_server_init shmem_ipc_invoke rx_chan=%d\n", rx_chan);
                    shmem_ipc_invoke(SIG_IPC_DRM + rx_chan, rx_chan, NO_WAIT);
                    dp->tid = 1;
                #endif
            }
		}
		
        printf("DRM FINAL: inuse=%d heavy=%d locked=%d\n", inuse, heavy, rv);
		ext_send_msg(rx_chan, false, "EXT inuse=%d heavy=%d locked=%d", inuse, heavy, rv);
		
        return true;    
    }
    
    // DRM can't run on this channel: lock_set above has told the extension it isn't locked.
    // Ignore every other command, including lock_clear, which would otherwise clear the
    // is_locked of the channel actually running DRM.
    if (dp == NULL) return true;

    if (strcmp(msg, "SET lock_clear") == 0) {
        is_locked = 0;
        DRM_close(rx_chan);
        printf("DRM lock_clear\n");
        return true;    
    }
    
    int run = 0;
    if (sscanf(msg, "SET run=%d", &run) == 1) {
        dp->run = run;
        dp->dbgUs = kiwi.dbgUs;
        for (int i = 0; i < 4; i++) dp->p_i[i] = p_i[i];
        printf("DRM run=%d rx_chan=%d dbgUs=%d p_i[0]=%d\n", run, rx_chan, dp->dbgUs, dp->p_i[0]);
        return true;
    }

    int test = 0;
    if (sscanf(msg, "SET test=%d", &test) == 1) {
        printf("DRM test=%d rx_chan=%d\n", test, rx_chan);
        dp->test = test;
        if (drm_info.s2p_start1 == NULL || drm_info.s2p_start2 == NULL) {
            dp->test = 0;
            return true;
        }

        if (dp->test) {
            dp->s2p = ((dp->test == 1)? dp->info->s2p_start1 : dp->info->s2p_start2);
            dp->tsamp = 0;
            
            // misuse ext_register_receive_iq_samps() to pushback audio samples from the test file
            ext_register_receive_iq_samps(drm_pushback_file_data, rx_chan);
        } else {
            ext_unregister_receive_iq_samps(rx_chan);
        }
        return true;
    }
    
    int lpf = 0;
    if (sscanf(msg, "SET lpf=%d", &lpf) == 1) {
        dp->use_LPF = lpf;
        rcprintf(rx_chan, "DRM lpf=%d rx_chan=%d\n", lpf);
        return true;
    }

    int svc = 0;
    if (sscanf(msg, "SET svc=%d", &svc) == 1) {
        dp->audio_service = svc - 1;
        return true;
    }
    
    int objID = 0;
    if (sscanf(msg, "SET journaline_objID=%d", &objID) == 1) {
        printf("DRM journaline_objID=0x%x\n", objID);
        dp->journaline_objID = objID;
        dp->journaline_objSet = true;
        return true;
    }
    
    int debug = 0;
    if (sscanf(msg, "SET debug=%d", &debug) == 1) {
        dp->debug = debug;
        return true;
    }
    
    int send_iq;
    if (sscanf(msg, "SET send_iq=%d", &send_iq) == 1) {
        dp->send_iq = send_iq? true:false;
        return true;
    }
    
    int monitor = 0;
    if (sscanf(msg, "SET monitor=%d", &monitor) == 1) {
        dp->monitor = monitor;
        return true;
    }
    
    if (strcmp(msg, "SET reset") == 0) {
        dp->reset = true;
        dp->i_epoch = dp->i_samples = dp->i_tsamples = 0;
        dp->no_input = dp->sent_silence = 0;
        dp->journaline_objID = 0;
        dp->journaline_objSet = true;
        return true;    
    }
    
    
    //  RSCI
    
    int profile;
    if (sscanf(msg, "SET profile=%d", &profile) == 1) {
        profile = CLAMP_TO(profile, 0, 5, 0);
        const char profile_c[] = { 'A', 'B', 'C', 'D', 'Q', 'M' };
        dp->rsci_profile = profile_c[profile];
        return true;
    }
    
    char *ip = NULL;    // xxx.xxx.xxx.xxx:ddddd (21 max)
    if (strncmp(msg, "SET rsci_ip=", 12) == 0) {
        int n = sscanf(msg, "SET rsci_ip=%32ms", &ip);
        bool err = true;
        int a=0, b=0, c=0, d=0, port=0;
        if (n == 1 && !kiwi_emptyStr(ip)) {
            int sl = strlen(ip);
            int consumed;
            int n = sscanf(ip, "%d.%d.%d.%d:%d%n", &a, &b, &c, &d, &port, &consumed);
            //printf("DRM: rsci_ip n=%d sl=%d consumed=%d\n", n, sl, consumed);
            if (n == 5 && consumed == sl && inet4_d_valid(a,b,c,d, port))
                err = false;
        }
        printf("DRM: rsci_ip err=%d %c:%d.%d.%d.%d:%d\n", err, dp->rsci_profile, a,b,c,d, port);
        if (err) {
            dp->rsci_ip[0] = '\0';
        } else {
            kiwi_snprintf_buf(dp->rsci_ip, "%d.%d.%d.%d:%d", a,b,c,d, port);
            printf("DRM: rsci_ip <%s>\n", dp->rsci_ip);
        }
        dp->rsci_err = err;
        dp->rsci_tx_seq++;
        ext_send_msg(rx_chan, false, "EXT rsci=%d", err);
        kiwi_asfree(ip);
        return true;
    }
    
    return false;
}

void DRM_poll(int rx_chan)
{
    if (rx_chan >= drm_info.drm_max_rx) return;
    
    drm_t *d = &DRM_SHMEM->drm[rx_chan];
    
    // relay data from DRM_msg_encoded()
    for (int i = 0; i < N_MSGBUF; i++) {
        if (d->msg_rx_seq[i] != d->msg_tx_seq[i]) {
            //printf("%d %s=%s\n", rx_chan, d->msg_cmd[i], d->msg_buf[i]);
            ext_send_msg_encoded(rx_chan, false, "EXT", d->msg_cmd[i], "%s", d->msg_buf[i]);
            d->msg_rx_seq[i] = d->msg_tx_seq[i];
        }
    }
    
    // relay data from DRM_data()
    if (d->data_rx_seq != d->data_tx_seq) {
        ext_send_msg_data(rx_chan, false, d->data_cmd, d->data_buf, d->data_nbuf);
        d->data_rx_seq = d->data_tx_seq;
    }
    
    #if 0
        conn_t *conn = rx_channels[rx_chan].conn;
        if (conn->ident_user) {
            static u4_t last_journaline_objID;
            int objID;
            if (sscanf(conn->ident_user, "%x", &objID) == 1 && objID != last_journaline_objID) {
                d->journaline_objID = objID;
                d->journaline_objSet = true;
                last_journaline_objID = objID;
                printf("DRM journaline_objID=0x%x\n", objID);
            }
        }
    #endif
}

static s2_t *drm_mmap(char *fn, int *words)
{
    int n;
    char *file;
    int fd;
    struct stat st;

    printf("DRM: mmap %s\n", fn);
    if ((fd = open(fn, O_RDONLY)) < 0) {
        printf("DRM: open failed\n");
        return NULL;
    }
    scall("drm fstat", fstat(fd, &st));
    printf("DRM: size=%d\n", st.st_size);
    file = (char *) mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (file == MAP_FAILED) {
        printf("DRM: mmap failed\n");
        return NULL;
    }
    *words = st.st_size / sizeof(s2_t);
    return (s2_t *) file;
}

bool DRM_enable;

void DRM_main();

ext_t DRM_ext = {
	"DRM",
	DRM_main,
	DRM_close,
	DRM_msgs,
	EXT_NEW_VERSION,
	EXT_NO_FLAGS,       // don't set EXT_FLAGS_HEAVY for ourselves
	DRM_poll
};

bool DRM_vars() {
    bool up_cfg = ext_vars(&DRM_ext, "DRM");

    // DRM extension related
    DRM_enable = cfg_default_bool("DRM.enable", true, &up_cfg);
    drm_nreg_chans = cfg_default_int("DRM.nreg_chans", DRM_NREG_CHANS_DEFAULT, &up_cfg);

    const char *s = cfg_string("DRM.test_file1", NULL, CFG_OPTIONAL);
	if (!s || strcmp(s, "Kuwait.15110.1.12k.iq.au") == 0) {
	    cfg_set_string("DRM.test_file1", "DRM.BBC.Journaline.au");
	    UPDATE_CFG_BREAK(up_cfg);
    }
    cfg_string_free(s);

    s = cfg_string("DRM.test_file2", NULL, CFG_OPTIONAL);
	if (!s || strcmp(s, "Delhi.828.1.12k.iq.au") == 0) {
	    cfg_set_string("DRM.test_file2", "DRM.KTWR.slideshow.au");
	    UPDATE_CFG_BREAK(up_cfg);
    }
    cfg_string_free(s);
    return up_cfg;
}

void DRM_main()
{
    drm_t *d;
    drm_info.drm_max_rx = DRM_MAX_RX;
    
    #ifdef DRM
        for (int i=0; i < DRM_MAX_RX; i++) {
            d = &DRM_SHMEM->drm[i];
            memset(d, 0, sizeof(drm_t));
            d->init = true;
        
            DRM_CHECK(d->magic1 = 0xcafe; d->magic2 = 0xbabe;)
            d->rx_chan = i;
            d->info = &drm_info;

            #ifdef DRM_SHMEM_DISABLE
            #else
                // Needs to be done as separate Linux process per channel because DRM_loop() is
                // long-running and there would be no time-slicing otherwise, i.e. no NextTask() equivalent.
                shmem_ipc_setup(stprintf("kiwi.drm-%02d", i), SIG_IPC_DRM + i, DRM_loop);
            #endif

            d->tsamp = 0;
        }
    
        ext_register(&DRM_ext);

        int words;
        const char *fn;
        char *fn2;
    
        fn = cfg_string("DRM.test_file1", NULL, CFG_OPTIONAL);
        if (!fn || *fn == '\0') return;
        asprintf(&fn2, "%s/samples/%s", DIR_CFG, fn);
        cfg_string_free(fn);
        drm_info.s2p_start1 = drm_mmap(fn2, &words);
        kiwi_asfree(fn2);
        if (drm_info.s2p_start1 == NULL) return;
        drm_info.s2p_end1 = drm_info.s2p_start1 + words;
        drm_info.tsamps1 = words / NIQ;

        fn = cfg_string("DRM.test_file2", NULL, CFG_OPTIONAL);
        if (!fn || *fn == '\0') return;
        asprintf(&fn2, "%s/samples/%s", DIR_CFG, fn);
        cfg_string_free(fn);
        drm_info.s2p_start2 = drm_mmap(fn2, &words);
        kiwi_asfree(fn2);
        if (drm_info.s2p_start2 == NULL) return;
        drm_info.s2p_end2 = drm_info.s2p_start2 + words;
        drm_info.tsamps2 = words / NIQ;
    #else
        printf("ext_register: \"DRM\" not configured\n");
        return;
    #endif
}

#endif
