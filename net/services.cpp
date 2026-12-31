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

// Copyright (c) 2014-2026 John Seamons, ZL4VO/KF6VO

#include "kiwi.h"
#include "types.h"
#include "config.h"
#include "services.h"
#include "mem.h"
#include "misc.h"
#include "timer.h"
#include "web.h"
#include "coroutines.h"
#include "mongoose.h"
#include "nbuf.h"
#include "cfg.h"
#include "net.h"
#include "ip_blacklist.h"
#include "str.h"
#include "jsmn.h"
#include "gps.h"
#include "leds.h"
#include "non_block.h"
#include "eeprom.h"
#include "rx_util.h"
#include "rx_waterfall.h"
#include "rx_snr.h"
#include "security.h"
#include "sha256.h"

#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <errno.h>

int utc_offset = -1, dst_offset = -1;
char *tzone_id = (char *) "null", *tzone_name = (char *) "null";

static void get_TZ(void *param)
{
	int n, status;
	char *cmd_p, *reply, *lat_lon;
	cfg_t cfg_tz;
	
    TaskSleepSec(10);   // under normal conditions ipinfo takes a few seconds to complete

	int report = 3;
	while (1) {
		float lat, lon;
		char *s;
		bool err, haveLatLon = false;
	
	    // Since get_TZ() is run at startup getting rx_gps from the cfg is okay, even with GPS
	    // continuous update enabled, because the value is updated on startup.
		lat_lon = (char *) cfg_string("rx_gps", NULL, CFG_OPTIONAL);
		if (lat_lon != NULL) {
			n = sscanf(lat_lon, "%*[^0-9+-]%f%*[^0-9+-]%f)", &lat, &lon);
			// consider default lat/lon to be the same as unset
			if (n == 2 && gps_isValid(lat_lon)) {
				lprintf("TIMEZONE: lat/lon from admin webpage config: (%f, %f)\n", lat, lon);
				haveLatLon = true;
			}
			cfg_string_free(lat_lon);
		}
	
	    #ifdef USE_GPS
	        // use hires to determine timezone in case location straddles a TZ boundary
            if (!haveLatLon && gps.StatLat) {
                lat = gps.sgnLat; lon = gps.sgnLon;
                lprintf("TIMEZONE: lat/lon from GPS: (%f, %f)\n", lat, lon);
                haveLatLon = true;
            }
        #endif
		
		// lowest priority since it will be least accurate
		if (!haveLatLon && kiwi.ipinfo_ll_valid) {
			lprintf("TIMEZONE: lat/lon from ipinfo: %s\n", kiwi.ipinfo_loc);
			lat = kiwi.ipinfo_lat; lon = kiwi.ipinfo_lon;
			haveLatLon = true;
		}
		
		if (!haveLatLon) {
			if (report) lprintf("TIMEZONE: no lat/lon available from admin webpage config, ipinfo or GPS\n");
			goto retry;
		}
		
		// current users:
		//  HFDL "show Kiwi" button
		kiwi.lowres_lat = ((int) roundf(lat)) & ~1;
		kiwi.lowres_lon = ((int) roundf(lon)) & ~1;
	
	    // NB: need to use a service like this (as opposed to a static .js solution) because of the dynamic nature of DST
        #define TZ_SERVER "timezonedb.com"
        asprintf(&cmd_p, "curl -Lsk --ipv4 \"https://api.timezonedb.com/v2.1/get-time-zone?key=HIHUSGTXYI55&format=json&by=position&lat=%f&lng=%f\" 2>&1",
            lat, lon);

        //printf("TIMEZONE: using %s\n", TZ_SERVER);
		reply = non_blocking_cmd(cmd_p, &status);
		kiwi_asfree(cmd_p);
		if (reply == NULL || status < 0 || WEXITSTATUS(status) != 0) {
			lprintf("TIMEZONE: %s curl error\n", TZ_SERVER);
		    kstr_free(reply);
			goto retry;
		}
	
	    //real_printf(kstr_sp(reply));
		json_init(&cfg_tz, kstr_sp(reply), "cfg_tz");
		kstr_free(reply);
		err = false;
		s = (char *) json_string(&cfg_tz, "status", &err, CFG_OPTIONAL);
		if (err) goto retry_tz;
		if (strcmp(s, "OK") != 0) {
			lprintf("TIMEZONE: %s returned status \"%s\"\n", TZ_SERVER, s);
			err = true;
		}
	    json_string_free(&cfg_tz, s);
		if (err) goto retry_tz;
		
        utc_offset = json_int(&cfg_tz, "gmtOffset", &err, CFG_OPTIONAL);
        if (err) goto retry_tz;
        dst_offset = 0;     // gmtOffset includes dst offset
        tzone_id = (char *) json_string(&cfg_tz, "abbreviation", NULL, CFG_OPTIONAL);
        tzone_name = (char *) json_string(&cfg_tz, "zoneName", NULL, CFG_OPTIONAL);
		
		lprintf("TIMEZONE: from %s for (%f, %f): utc_offset=%d/%.1f dst_offset=%d/%.1f\n",
			TZ_SERVER, lat, lon, utc_offset, (float) utc_offset / 3600, dst_offset, (float) dst_offset / 3600);
		lprintf("TIMEZONE: \"%s\", \"%s\"\n", tzone_id, tzone_name);
		s = tzone_id; tzone_id = kiwi_str_encode(s); json_string_free(&cfg_tz, s);
		s = tzone_name; tzone_name = kiwi_str_encode(s); json_string_free(&cfg_tz, s);
		
	    json_release(&cfg_tz);
		return;
retry_tz:
	    json_release(&cfg_tz);

retry:
		if (report) {
		    lprintf("TIMEZONE: will retry..\n");
		    report--;
		}
		TaskSleepSec(MINUTES_TO_SEC(1));
	}
}

// done this way because passwords containing single and double quotes are impossible
// to get to chpasswd via a shell invocation
static void set_pwd_task(void *param)
{
    char *cmd_p = (char *) param;
    
    #define PIPE_R 0
    #define PIPE_W 1
    static int si[2];
    scall("P pipe", pipe(si));


	pid_t child_pid;
	scall("fork", (child_pid = fork()));
	
	if (child_pid == 0) {
        scall("C dup PIPE_R", dup2(si[PIPE_R], STDIN_FILENO)); scall("C close PIPE_W", close(si[PIPE_W]));
        scall("C execl", execl("/usr/sbin/chpasswd", "/usr/sbin/chpasswd", (char *) NULL));
        child_exit(EXIT_FAILURE);
    }
    
    scall("P close PIPE_R", close(si[PIPE_R]));
    scall("P write PIPE_W", write(si[PIPE_W], cmd_p, strlen(cmd_p)));
    scall("P close PIPE_W", close(si[PIPE_W]));
}

void my_kiwi_register(bool reg, int root_pwd_unset, int debian_pwd_default)
{
    char *cmd_p, *cmd_p2;
    int status;

    cmd_p2 = (char *) "";
    if (root_pwd_unset || debian_pwd_default)
        cmd_p2 = kstr_asprintf(cmd_p2, "&r=%d&d=%d", root_pwd_unset, debian_pwd_default);

    char *kiwisdr_com = DNS_lookup_result("my_kiwi", "kiwisdr.com", &net.ips_kiwisdr_com);
    int dom_stat = (net.dom_sel == DOM_SEL_REV)? net.proxy_status : (DUC_enable_start? net.DUC_status : -1);
    int rev_auto = admcfg_true("rev_auto")? 1:0;
    const char *admin_user, *admin_host;
    if (rev_auto) {
        admin_user = admcfg_string("rev_auto_user", NULL, CFG_OPTIONAL);
        admin_host = admcfg_string("rev_auto_host", NULL, CFG_OPTIONAL);
    } else {
        admin_user = admcfg_string("rev_user", NULL, CFG_OPTIONAL);
        admin_host = admcfg_string("rev_host", NULL, CFG_OPTIONAL);
    }
    printf("my_kiwi_register dom=%d dom_%s dom_stat=%d rev_auto=%d user=%s host=%s\n",
        net.dom_sel, dom_type_s[net.dom_sel], dom_stat, rev_auto, admin_user, admin_host);
    char *user = kiwi_str_encode((char *) admin_user);
    char *host = kiwi_str_encode((char *) admin_host);
    admcfg_string_free(admin_user); admcfg_string_free(admin_host);

    const char *server_url = cfg_string("server_url", NULL, CFG_OPTIONAL);
    if (kiwi_emptyStr(server_url)) server_url = strdup("ERROR");
    int add_nat = admcfg_true("auto_add_nat")? 1:0;
    int dhcp = admcfg_true("use_static")? 0:1;

    const char *admin_email = cfg_string("admin_email", NULL, CFG_OPTIONAL);
    char *email = kiwi_str_encode((char *) admin_email);
    cfg_string_free(admin_email);

    // proxy always uses port 8073
    int server_port = (net.dom_sel == DOM_SEL_REV)? 8073 : net.port_ext;
    int mtu = mtu_v[cfg_int_("ethernet_mtu")];

    asprintf(&cmd_p, "curl -Ls --show-error --ipv4 --connect-timeout 5 "
        "\"%s/php/my_kiwi.php?auth=308bb2580afb041e0514cd0d4f21919c&"
        "url=http://%s:%d&mac=%s&add_nat=%d&hn=%s&"
        "pub=%s&pvt=%s&"
        "port=%d&dhcp=%d&jq=%d&"
        "email=%s&ver=%d.%d&deb=%d.%d&model=%d&plat=%d&"
        "dom=%d&dom%s&dom_stat=%d&auto=%d&user=%s&host=%s&"
        "dna=%08x%08x&apu=%d&mtu=%d&serno=%d&reg=%d&vr=%x&up=%d"
        "%s\"",
        kiwisdr_com,
        server_url, server_port, net.mac, add_nat, kiwi_str_encode_static(net.hostname),
        net.pub_valid? net.ip_pub : "not_valid", net.pvt_valid? net.ip_pvt : "not_valid",
        net.use_ssl? net.port_http_local : net.port, dhcp, kiwi_file_exists("/usr/bin/jq"),
        email, version_maj, version_min, debian_maj, debian_min, kiwi.model, kiwi.platform,
        net.dom_sel, dom_type_s[net.dom_sel], dom_stat, rev_auto, user, host,
        PRINTF_U64_ARG(net.dna), admin_pwd_unsafe(),
        mtu, kiwi.serno, kiwi.isPublic, kiwi.vr, timer_sec(),
        kstr_sp(cmd_p2));
    cfg_string_free(server_url);
    kiwi_ifree(user, "user"); kiwi_ifree(host, "host");
    kiwi_ifree(email, "email");

    kstr_free(non_blocking_cmd(cmd_p, &status));
    kiwi_asfree(cmd_p); kstr_free(cmd_p2);
    lprintf("MY_KIWI: %sregister\n", reg? "":"un");
}

void proxy_frpc_setup(const char *proxy_server, const char *user, const char *host, int port)
{
    const char *actual_proxy_server;
    if (kiwi_emptyStr(user) || kiwi_emptyStr(host) || kiwi_emptyStr(proxy_server))
        return;

    //#define FRP_TEST
    #ifdef FRP_TEST
        actual_proxy_server = "frp.kiwisdr.com";
        //#define FRPC_BIN "frpc_test"
        #define FRPC_BIN "frpc"
    #else
        // redirect selected NNNNN.proxy.kiwisdr.com => proxy2.kiwisdr.com
        bool proxy2 = false;
        if (isdigit(host[0])) {
            int serno = strtol(host, NULL, 10);
            if (serno >= 21000 && serno <= 22499) proxy2 = true;
        }
        actual_proxy_server = proxy2? "proxy2.kiwisdr.com" : proxy_server;
        #define FRPC_BIN "frpc"
    #endif

    lprintf("PROXY: init frpc.ini: actual_proxy_server=%s\n", actual_proxy_server);
    char *cmd_p;
    asprintf(&cmd_p, "sed -e s/SERVER/%s/ -e s/USER/%s/ -e s/HOST/%s/ -e s/PORT/%d/ %s >%s",
        actual_proxy_server, user, host, port, DIR_CFG "/frpc.template.ini", DIR_CFG "/frpc.ini");
    printf("PROXY: %s\n", cmd_p);
    system(cmd_p);
    kiwi_asfree(cmd_p);
}

static void misc_NET(void *param)
{
    char *cmd_p, *cmd_p2 = NULL;
    int status, err, rc;
    
    // find and remove known viruses, mostly as a result of Debian root/debian accounts
    // without passwords on networks with ssh open to the Internet
    kiwi.vr = 0;
    struct stat st;
    
    #define VR_CHK 0
    #define VR_REM 1
    #define VR_CMD 2
    #define VR_RC  3

	#define VR_NONE             0x00000000
	#define VR_DOT_KOWORKER     0x00000001
	#define VR_DOT_CRON         0x00000002
    #define VR_IRQ0             0x00000004
    #define VR_IRQ1             0x00000008
    #define VR_IRQ2             0x00000010
    #define VR_PTY              0x00000020
    #define VR_UPDATE_XML       0x00000040

	#define VR_DOT_PROFILES     0x00010000

	#define VR_CRONTAB_ROOT     0x10000000
	#define VR_CRONTAB_DEBIAN   0x20000000

    #define CK(f, a, r, ...) \
        err = stat(f, &st); \
        if (err == 0) { \
            if (strlen(STRINGIFY(__VA_ARGS__)) == 0) { \
                kiwi.vr |= r; \
                /*lprintf("CK vr|=0x%x %s\n", r, f);*/ \
                if (a == VR_REM) scalle(f, unlink(f)); \
            } else { \
                /*lprintf("CK vr|=0x%x cmd: \"%s\"\n", r, STRINGIFY(__VA_ARGS__));*/ \
                rc = 0; \
                __VA_ARGS__ ; \
                kiwi.vr |= (a == VR_RC)? (rc? r : 0) : r; \
            } \
        } else { \
            if (errno != ENOENT) perror(f); \
        }
    
    // files
    CK("/usr/bin/.koworker",    VR_REM, VR_DOT_KOWORKER);
    CK("/usr/bin/.cron",        VR_REM, VR_DOT_CRON);
    CK("/home/debian/irq0",     VR_REM, VR_IRQ0);
    CK("/home/debian/irq1",     VR_REM, VR_IRQ1);
    CK("/home/debian/irq2",     VR_REM, VR_IRQ2);
    CK("/home/debian/pty",      VR_REM, VR_PTY);
    CK("/usr/sbin/update-xml",  VR_REM, VR_UPDATE_XML);

    // dirs
    // NB: dir ".profiles/" not file ".profile"
    #define F_PR "/root/.profiles/"
    CK(F_PR, VR_CMD, VR_DOT_PROFILES, (system("rm -rf " F_PR)));
    
    // crontabs
    #define F_CT "/var/spool/cron/crontabs/root"
    CK(F_CT, VR_RC, VR_CRONTAB_ROOT, (rc = system("cp " F_CT " /tmp/ct; sed -i -f " DIR_CFG "/v.sed " F_CT "; diff -q " F_CT " /tmp/ct")));

    #define F_DCT "/var/spool/cron/crontabs/debian"
    CK(F_DCT, VR_RC, VR_CRONTAB_DEBIAN, (rc = system("cp " F_DCT " /tmp/dct; sed -i -f " DIR_CFG "/vd.sed " F_DCT "; diff -q " F_DCT " /tmp/dct")));

    system("rm -f /tmp/ct /tmp/dct");
    lprintf("vr=0x%x\n", kiwi.vr);
    
    // apply passwords to password-less root/debian accounts
    int root_pwd_unset=0, debian_pwd_default=0;
    bool error;
    bool passwords_checked = admcfg_bool("passwords_checked", &error, CFG_OPTIONAL);
    if (error) passwords_checked = false;
    bool onetime_password_check = admcfg_bool("onetime_password_check", NULL, CFG_REQUIRED);

    if (onetime_password_check == false) {
        if (passwords_checked) admcfg_rem_bool("passwords_checked");    // for Kiwis that prematurely updated to v1.353
        lprintf("SECURITY: One-time check of Linux passwords..\n");

        status = non_blocking_cmd_system_child("kiwi.chk_pwd", "grep -q '^root::' /etc/shadow", POLL_MSEC(250));
        root_pwd_unset = (WEXITSTATUS(status) == 0)? 1:0;
        if (!root_pwd_unset && debian_ver >= 11) {
            status = non_blocking_cmd_system_child("kiwi.chk_pwd", "grep -q '^root:$y$j9T$lTPmWl28QqgcbJAEAXpLG.$uZrtdkucDJ.DhOP32b2/9taPXDYIgNCNzYIcxZmCV18:' /etc/shadow", POLL_MSEC(250));
            root_pwd_unset = (WEXITSTATUS(status) == 0)? 1:0;
        }
        
        const char *what = "set to the default";
        status = non_blocking_cmd_system_child("kiwi.chk_pwd", "grep -q '^debian:rcdjoac1gVi9g:' /etc/shadow", POLL_MSEC(250));
        debian_pwd_default = (WEXITSTATUS(status) == 0)? 1:0;
        if (debian_pwd_default == 0) {
            status = non_blocking_cmd_system_child("kiwi.chk_pwd", "grep -q '^debian::' /etc/shadow", POLL_MSEC(250));
            debian_pwd_default = (WEXITSTATUS(status) == 0)? 1:0;
            what = "unset";
        }

        bool need_serno_but_zero = false;
        const char *which;

        #ifdef CRYPT_PW
            if (kiwi.serno != 0) {
                asprintf(&cmd_p2, "%d", kiwi.serno);
                which = "Kiwi serial number";
            } else {
                need_serno_but_zero = true;
            }
        #else
            #if 0
                const char *admin_pwd = admcfg_string("admin_password", &error, CFG_OPTIONAL);
                if (!error && admin_pwd != NULL && *admin_pwd != '\0') {
                    cmd_p2 = strdup(admin_pwd);
                    which = "Kiwi admin password";
                    admcfg_string_free(admin_pwd);
                } else
            #endif
            if (kiwi.serno != 0) {
                asprintf(&cmd_p2, "%d", kiwi.serno);
                //which = "Kiwi serial number (because Kiwi admin password unset)";
                which = "Kiwi serial number";
            } else {
                need_serno_but_zero = true;
            }
        #endif

        if (need_serno_but_zero) {
            // NB: don't set onetime_password_check true because serno or admin pwd
            // might be setup in the future and we'll have another chance to do this.
            //lprintf("SECURITY: WARNING admin password unset AND serial number is zero, so no password changes made.\n");
            lprintf("SECURITY: WARNING serial number is zero, so no password changes made.\n");
        } else {
            // 
            admcfg_set_bool_save("onetime_password_check", true);

            if (root_pwd_unset) {
                lprintf("SECURITY: WARNING Linux \"root\" password is unset!\n");
                lprintf("SECURITY: Setting it to %s\n", which);
                asprintf(&cmd_p, "root:%s", cmd_p2);
                status = child_task("kiwi.set_pwd", set_pwd_task, POLL_MSEC(250), cmd_p);
                status = WEXITSTATUS(status);
                lprintf("SECURITY: \"root\" password set returned status=%d (%s)\n", status, status? "FAIL":"OK");
                kiwi_asfree(cmd_p);
            }

            if (debian_pwd_default) {
                lprintf("SECURITY: WARNING Linux \"debian\" account password is %s!\n", what);
                lprintf("SECURITY: Setting it to %s\n", which);
                asprintf(&cmd_p, "debian:%s", cmd_p2);
                status = child_task("kiwi.set_pwd", set_pwd_task, POLL_MSEC(250), cmd_p);
                status = WEXITSTATUS(status);
                lprintf("SECURITY: \"debian\" password set returned status=%d (%s)\n", status, status? "FAIL":"OK");
                kiwi_asfree(cmd_p);
            }
        }

        kiwi_asfree(cmd_p2);
    }

    // need private/local IP for DUC & proxy to start properly
    NET_WAIT_COND("DUC/proxy", "misc_NET", net.pvt_valid);
    
    // DUC
	system("killall -q noip2");
	if (admcfg_true("duc_enable")) {
		lprintf("starting noip.com DUC\n");
		DUC_enable_start = true;
		
    	if (background_mode)
			system("sleep 1; /usr/local/bin/noip2 -k -c " DIR_CFG "/noip2.conf");
		else
			system("sleep 1; " BUILD_DIR "/gen/noip2 -k -c " DIR_CFG "/noip2.conf");
	}

    // reverse proxy
	bool proxy = (net.dom_sel == DOM_SEL_REV);
    const char *proxy_server = admcfg_string("proxy_server", NULL, CFG_REQUIRED);
	lprintf("PROXY: %s dom_sel_menu=%d %s\n", proxy? "YES":"NO", net.dom_sel, proxy_server);
	
	if (proxy) {
	    // Always setup at startup in case cfg has become out-of-sync with frpc.ini
	    //if (!kiwi_file_exists(DIR_CFG "/frpc.ini")) {
            bool rev_auto = admcfg_true("rev_auto");
            const char *user, *host;
            if (rev_auto) {
                user = admcfg_string("rev_auto_user", NULL, CFG_OPTIONAL);
                host = admcfg_string("rev_auto_host", NULL, CFG_OPTIONAL);
            } else {
                user = admcfg_string("rev_user", NULL, CFG_OPTIONAL);
                host = admcfg_string("rev_host", NULL, CFG_OPTIONAL);
            }
            lprintf("PROXY: no " DIR_CFG "/frpc.ini cfg file\n");
            lprintf("PROXY: rev_auto=%d user=%s host=%s proxy_server=%s\n",
                rev_auto, user, host, proxy_server);

            proxy_frpc_setup(proxy_server, user, host, net.port_ext);
            admcfg_string_free(user); admcfg_string_free(host);
	    //}
	    
		lprintf("PROXY: starting frpc\n");
		rev_enable_start = true;
		proxy_frpc_restart();
	}
	admcfg_string_free(proxy_server);

    // register for my.kiwisdr.com
    // this must be at the end of the routine since it waits an arbitrary amount of time
    
    NET_WAIT_COND("my_kiwi", "misc_NET", net.pub_valid);
    
    if (net.dom_sel == DOM_SEL_REV) {
        // wait for proxy to get running
        TaskSleepSec(10);
    }

    if (admcfg_true("my_kiwi")) {
        my_kiwi_register(true, root_pwd_unset, debian_pwd_default);
    }
}

void proxy_frpc_restart()
{
    system("killall -q " FRPC_BIN);
    system("sleep 1");
    TaskWakeup(kiwi.proxy_task_tid);
}

static int _frpc_func(void *param)
{
	nbcmd_args_t *args = (nbcmd_args_t *) param;
	if (args->kstr == NULL)
        return WEXITSTATUS(args->cmd_stat);      // cmd_stat only valid at end of cmd output
    else
        return 0;
}

static void proxy_task(void *param)
{
    char *cmd_p;
    int rv;

    asprintf(&cmd_p, "/usr/local/bin/" FRPC_BIN " -c " DIR_CFG "/frpc.ini");
    
    // Wait for wakeup on server restart or when admin makes proxy cfg changes.
    // Never stops after that (until next server restart with proxy disabled).
    // Just keeps restarting if connection timeout or abnormal exit.
    TaskSleepReason("wait start");
    int auth_retry = 0;

    while (1) {
        if (net.dom_sel != DOM_SEL_REV)
            TaskSleepReason("wait enable");

        //printf("proxy_task WAKEUP\n");
        rv = non_blocking_cmd_func_foreach("kiwi.proxy", cmd_p, _frpc_func, 0, 1000);
        rv = WEXITSTATUS(rv);
        if (rv == 42) {

            // we've seen this, where the initial proxy auth fails for some reason,
            // but succeeds on a retry
            auth_retry++;
            if (auth_retry <= 4) {
                lprintf("PROXY: proxy_task AUTH-RETRY\n");
            } else {
                // no point in continuing if there is no valid client authorization (i.e. user key invalid)
                lprintf("PROXY: proxy_task EXIT client authorization failed\n");
                net.proxy_status = PR_BAD_USER_KEY;     // for benefit of my.kiwisdr.com
                break;
            }
        } else
        if (rv == 143) {    // 128 + 15(SIGTERM)
            lprintf("PROXY: proxy_task RESTART\n");
        } else {
            lprintf("PROXY: proxy_task RETRY rv=%d see /var/log/frpc.log for possible error messages\n", rv);
        }
        TaskSleepReasonSec("restart", 15);
    };
}

static bool ipinfo_json(int https, const char *url, const char *path, const char *ip_s, const char *lat_s = NULL, const char *lon_s = NULL)
{
	int n;
	char *s;
	
	int stat;
	char *cmd_p, *reply;
	
	//#define TEST_NO_IPINFO_SERVERS
	#ifdef TEST_NO_IPINFO_SERVERS
	    if (https) {
            TaskSleepSec(5);
	        return false;
	    }
	#endif
	
    asprintf(&cmd_p, "curl -Ls --ipv4 --connect-timeout 5 \"http%s://%s/%s\" 2>&1", https? "s":"", url, path);
    //printf("IPINFO: <%s>\n", cmd_p);
    
    reply = non_blocking_cmd(cmd_p, &stat);
    kiwi_asfree(cmd_p);

    int estat = WEXITSTATUS(stat);
    if (stat < 0 || estat != 0) {
        lprintf("IPINFO: failed for %s stat=%d %s\n", url, estat, (estat == 28)? "TIMEOUT":"");
        kstr_free(reply);
        return false;
    }
    char *rp = kstr_sp(reply);
    //printf("IPINFO: returned <%s>\n", rp);

	cfg_t cfg_ip;
    //rp[0]=':';    // inject parse error for testing
	bool ret = json_init(&cfg_ip, rp, "cfg_ip");
	if (ret == false) {
        lprintf("IPINFO: JSON parse failed for %s\n", url);
        kstr_free(reply);
	    json_release(&cfg_ip);
	    return false;
	}
	//json_walk(&cfg_ip, NULL, cfg_print_tok, NULL);
    kstr_free(reply);
	
	ret = false;
	s = (char *) json_string(&cfg_ip, ip_s, NULL, CFG_OPTIONAL);
	if (s != NULL) {
        kiwi_strncpy(net.ip_pub, s, NET_ADDRSTRLEN);
        iparams_add("IP_PUB", s);
        json_string_free(&cfg_ip, s);
        net.pub_valid = true;
		lprintf("IPINFO: public ip %s from %s\n", net.ip_pub, url);
        ret = true;
    }
	
	if (lat_s && lon_s) {
        bool err;
        double lat, lon;
        
        // try as numbers
        lat = json_float(&cfg_ip, lat_s, &err, CFG_OPTIONAL);
        if (!err) {
            lon = json_float(&cfg_ip, lon_s, &err, CFG_OPTIONAL);
            if (!err) {
                kiwi.ipinfo_lat = lat; kiwi.ipinfo_lon = lon; kiwi.ipinfo_ll_valid = true;
            }
        }
        
        // try as strings
        if (!kiwi.ipinfo_ll_valid) {
            s = (char *) json_string(&cfg_ip, lat_s, NULL, CFG_OPTIONAL);
            if (s != NULL) {
                n = sscanf(s, "%f", &kiwi.ipinfo_lat);
                json_string_free(&cfg_ip, s);
                if (n == 1) {
                    s = (char *) json_string(&cfg_ip, lon_s, NULL, CFG_OPTIONAL);
                    if (s != NULL) {
                        n = sscanf(s, "%f", &kiwi.ipinfo_lon);
                        json_string_free(&cfg_ip, s);
                        if (n == 1) kiwi.ipinfo_ll_valid = true;
                    }
                }
            }
        }
        
        if (kiwi.ipinfo_ll_valid) {
			lat = kiwi.ipinfo_lat; lon = kiwi.ipinfo_lon;
            asprintf(&kiwi.ipinfo_loc, "(%f, %f)", lat, lon);
            latLon_t loc;
            loc.lat = lat;
            loc.lon = lon;
            latLon_to_grid6(&loc, kiwi.ipinfo_grid6);
            lprintf("IPINFO: lat/lon=%s grid=%s from %s\n", kiwi.ipinfo_loc, kiwi.ipinfo_grid6, url);
        }
    }

	json_release(&cfg_ip);
	return ret;
}

static int _UPnP_port_open(void *param)
{
	nbcmd_args_t *args = (nbcmd_args_t *) param;
	char *rp = kstr_sp(args->kstr);
	int rtn = 0;
	
    if (args->kstr != NULL) {
        printf("UPnP: %s\n", rp);
        if (strstr(rp, "code 718")) {
            lprintf("UPnP: NAT port mapping in local network firewall/router already exists\n");
            rtn = 3;
        } else
        if (strstr(rp, "is redirected to")) {
            lprintf("UPnP: NAT port mapping in local network firewall/router created\n");
            rtn = 1;
        } else
        if (strstr(rp, "UPNP_DeletePortMapping() returned :")) {
            lprintf("UPnP: NAT port mapping in local network firewall/router deleted\n");
            rtn = 7;
        } else {
            lprintf("UPnP: No IGD UPnP local network firewall/router found\n");
            lprintf("UPnP: See kiwisdr.com for help manually adding a NAT rule on your firewall/router\n");
            rtn = 2;
        }
    } else {
        lprintf("UPnP: command failed?\n");
        rtn = 4;
    }

    return rtn;
}

static void UPnP_port_open_task(void *param)
{
    char *cmd_p;
    int status, exit_status;
    int delete_nat = (int) FROM_VOID_PARAM(param);
    printf("UPnP_port_open_task: delete_nat=%d\n", delete_nat);

    if (delete_nat) {
        asprintf(&cmd_p, "upnpc %s-d %d TCP 2>&1",
            (net.pvt_valid == IPV6)? "-6 " : "",
            net.port_ext);
    } else {
        asprintf(&cmd_p, "upnpc %s%s-a %s %d %d TCP 2>&1",
            (debian_ver != 7)? "-e KiwiSDR " : "",
            (net.pvt_valid == IPV6)? "-6 " : "",
            net.ip_pvt, net.port, net.port_ext);
    }
    net_dprintf2("UPnP: %s\n", cmd_p);

    status = non_blocking_cmd_func_forall("kiwi.UPnP", cmd_p, _UPnP_port_open, 0, POLL_MSEC(1000));
    if (WIFEXITED(status) && (exit_status = WEXITSTATUS(status))) {
        net.auto_nat = exit_status;
        net_dprintf2("UPnP_port_open_task: net.auto_nat=%d\n", net.auto_nat);
    } else {
        net.auto_nat = 4;      // command failed
    }
    kiwi_asfree(cmd_p);
    
    #ifdef USE_SSL
        if (delete_nat) return;

        if (net.use_ssl && net.port_ext != 80) {
            asprintf(&cmd_p, "upnpc %s%s-a %s 80 80 TCP 2>&1",
                (debian_ver != 7)? "-e KiwiSDR " : "",
                (net.pvt_valid == IPV6)? "-6 " : "",
                net.ip_pvt);
            printf("UPnP: %s\n", cmd_p);
            status = non_blocking_cmd_func_forall("kiwi.UPnP", cmd_p, _UPnP_port_open, 0, POLL_MSEC(1000));
            if (WIFEXITED(status) && (exit_status = WEXITSTATUS(status))) {
                printf("UPnP_port_open_task: ACME HTTP-01 port exit_status=%d\n", exit_status);
            } else {
                printf("UPnP_port_open_task: ACME HTTP-01 port status=%d\n", status);
            }
            kiwi_asfree(cmd_p);
        }

        //#define TEST_HTTP_LOCAL
        #ifdef TEST_HTTP_LOCAL
            if (net.use_ssl) {
                asprintf(&cmd_p, "upnpc %s%s-a %s %d %d TCP 2>&1",
                    (debian_ver != 7)? "-e KiwiSDR " : "",
                    (net.pvt_valid == IPV6)? "-6 " : "",
                    net.ip_pvt, net.port_http_local, net.port_http_local);
                printf("UPnP: %s\n", cmd_p);
                status = non_blocking_cmd_func_forall("kiwi.UPnP", cmd_p, _UPnP_port_open, 0, POLL_MSEC(1000));
                if (WIFEXITED(status) && (exit_status = WEXITSTATUS(status))) {
                    printf("UPnP_port_open_task: local HTTP port %d exit_status=%d\n", exit_status);
                } else {
                    printf("UPnP_port_open_task: local HTTP port %d status=%d\n", status);
                }
                kiwi_asfree(cmd_p);
            }
        #endif
    #endif
}

void UPnP_port(nat_delete_e nat_delete)
{
    // Requires net.ip_pvt
    // Attempt to open NAT port in local network router using UPnP (if router supports IGD).
    // Saves Kiwi admin the hassle of figuring out how to do this manually on their router.
    net.auto_nat = 0;
    bool add_nat = admcfg_true("auto_add_nat");
    printf("UPnP_port: auto_add_nat=%d\n", add_nat);
    if (debian_ver == 7 && net.pvt_valid == IPV6) {
        lprintf("auto NAT: not with Debian 7 and IPV6\n");
    } else {
        if (!add_nat && nat_delete == NAT_NO_DELETE) {
            lprintf("auto NAT: is set false\n");
        } else {
            net.auto_nat = add_nat? 5:6;    // mark pending
            int delete_nat = add_nat? 0:1;
            CreateTask(UPnP_port_open_task, TO_VOID_PARAM(delete_nat), SERVICES_PRIORITY);
        }
    }
}

static void pvt_NET(void *param)
{
	int n, retry;
	char *reply;

    // make sure /etc/resolv.conf exists
    off_t fsize = kiwi_file_size("/etc/resolv.conf");
    if (fsize <= 0) {
        lprintf("### /etc/resolv.conf missing or zero length, setting to default nameserver 1.1.1.1\n");
        system("echo nameserver 1.1.1.1 >/etc/resolv.conf");
    } else
    
    // make sure well-known DNS server 1.1.1.1 is available as backup
    if (system("grep '1.1.1.1' /etc/resolv.conf >/dev/null 2>&1")) {
        system("echo nameserver 1.1.1.1 >>/etc/resolv.conf");
    }

    const int dhcp_delays[N_DHCP_DELAY] = {10, 30, 60, 90, 120, 0};     // 0 => unlimited
    int dhcp_delay = dhcp_delays[kiwi.dhcp_delay];
    if (dhcp_delay)
        hlprintf(H_MAGENTA, "NET: DHCP retry delay %d secs\n", dhcp_delay);
    else
        hlprintf(H_MAGENTA, "NET: DHCP retry delay UNLIMITED\n");

	for (retry = 0; true;) {

		// get Ethernet interface MAC address
		if (!net.mac_valid) {
            reply = read_file_string_reply("/sys/class/net/eth0/address");
            if (reply != NULL) {
                n = sscanf(kstr_sp(reply), "%17s", net.mac);
                check(n == 1);
                kstr_free(reply);
                kiwi_snprintf_buf(net.mac_no_delim, "%.2s%.2s%.2s%.2s%.2s%.2s",
                    &net.mac[0], &net.mac[3], &net.mac[6], &net.mac[9], &net.mac[12], &net.mac[15]);
                printf("NET: eth0 MAC %s (%s)\n", net.mac, net.mac_no_delim);
                net.mac_valid = true;
                
                SHA256_CTX ctx;
                sha256_init(&ctx);
                sha256_update_str(&ctx, net.mac_no_delim);
                sha256_update_str(&ctx, stprintf("%d", kiwi.serno));
                BYTE hash[SHA256_BLOCK_SIZE];
                sha256_final(&ctx, hash);
                mg_bin2str(net.unique_id, hash, N_UNIQUE_ID_BYTES);
                printf("NET: unique_id=%s\n", net.unique_id);
            }
        }
		
		// get our private IP for use with e.g. admin local network bypass
        #define LOCAL_IP_RETRY_WAIT 3
        find_local_IPs(retry);      // sets the net.*_valid vars
        
		if (net.test_slow_dhcp_secs) {
		    if (retry < (net.test_slow_dhcp_secs / LOCAL_IP_RETRY_WAIT)) {
		        net.ip4_valid = net.ip4_6_valid = false;
		        net.pvt_valid = IPV_NONE;
		    }
		}

        if (net.ip4_valid || net.ip4_6_valid) {
            if (retry) hlprintf(H_GREEN, "NET: private ipv4 address after %d retries, %d secs\n", retry, retry * LOCAL_IP_RETRY_WAIT);
            net.pvt_valid = IPV4;
        }

        // give preference to IPv4 by waiting before accepting any IPv6 addresses
        bool timeout = (dhcp_delay != 0 && (retry * LOCAL_IP_RETRY_WAIT) > dhcp_delay);
        if (timeout && net.pvt_valid == IPV_NONE && (net.ip6_valid || net.ip6LL_valid)) {
            hlprintf(H_YELLOW, "NET: no private ipv4 address after %d retries, %d secs, but ipv6%s address found\n",
                retry, retry * LOCAL_IP_RETRY_WAIT, !net.ip6_valid? "(local link)" : "");
            net.pvt_valid = IPV6;
	    }
	    
	    // FIXME: is this strategy with ipv6 desirable when ipv4 is long delayed?
	    if (!net.auto_nat_valid && net.pvt_valid != IPV_NONE) {
	        UPnP_port(NAT_NO_DELETE);
            net.auto_nat_valid = true;
	    }

        if (net.pvt_valid != IPV_NONE)
            break;

        TaskSleepSec(LOCAL_IP_RETRY_WAIT);
        retry++;
        hlprintf(H_CYAN, "NET: no private ipv4 address after %d retries, %d secs\n", retry, retry * LOCAL_IP_RETRY_WAIT);
    }
    
    if (net.pvt_valid != IPV_NONE) {
        rx_send_config(SM_SND_ADM_ALL);
    }

    DNS_lookup("kiwisdr.com",        &net.ips_kiwisdr_com,        KIWISDR_COM_PUBLIC_IP);
    DNS_lookup("forum.kiwisdr.com",  &net.ips_forum_kiwisdr_com,  FORUM_KIWISDR_COM_PUBLIC_IP);
    DNS_lookup("freedv.kiwisdr.com", &net.ips_freedv_kiwisdr_com, FREEDV_KIWISDR_COM_PUBLIC_IP);
}

static void pub_NET(void *param)
{
    char *kiwisdr_com = DNS_lookup_result("pub_NET", "kiwisdr.com", &net.ips_kiwisdr_com);
    
    // get our public IP and possibly lat/lon
    #define N_IPINFO_SERVERS 4
    u4_t i = timer_us();   // mix it up a bit
    #define N_IPINFO_RETRY 6
    int retry = 0;
    bool okay = false;
    do {
        // don't use kiwisdr.com during first half of retries since it doesn't provide lat/lon
        i = (i+1) % ((retry < N_IPINFO_RETRY/2)? (N_IPINFO_SERVERS-1) : N_IPINFO_SERVERS);

        if (i == 0) okay = ipinfo_json(1, "ipapi.co", "json", "ip", "latitude", "longitude");
        else
        if (i == 1) okay = ipinfo_json(1, "get.geojs.io", "v1/ip/geo.json", "ip", "latitude", "longitude");
        else
        if (i == 2) okay = ipinfo_json(0, "ip-api.com", "json", "query", "lat", "lon");
        else
        // must be last
        if (i == 3) okay = ipinfo_json(0, kiwisdr_com, "php/update.php/?pubip=94e2473e8df4e92a0c31944ec62b2a067c26b8d0", "ip");

        retry++;
    } while (!okay && retry <= N_IPINFO_RETRY);   // make multiple attempts
    if (!okay) {
        lprintf("IPINFO: ### FAILED for all ipinfo servers ###\n");
    } else {
        // updates places waiting to receive a valid public IP e.g. admin network tab
        rx_send_config(SM_SND_ADM_ALL);
    }
}

/*
static void git_commits(void *param)
{
	int i, n, status;
	char *reply;

    reply = non_blocking_cmd("git log --format='format:%h %ad %s' --grep='^v[1-9]' --grep='^release v[1-9]' | head", &status);
    char *rp = kstr_sp(reply);

    if (status >= 0 && reply != NULL) {
        //TaskSleepSec(15);
        while (*rp != '\0') {
            char *rpe = strchr(rp, '\n');
            if (rpe == NULL)
                break;
            int slen = rpe - rp;

            char sha[16], date[16], time[16], tz[16], msg[256];
            int vmaj, vmin;
            n = sscanf(rp, "%15s %15s %15s %15s v%d.%d: %255[^\n]", sha, date, time, tz, &vmaj, &vmin, msg);
            if (n != 7)
                n = sscanf(rp, "%15s %15s %15s %15s release v%d.%d: %255[^\n]", sha, date, time, tz, &vmaj, &vmin, msg);
            if (n != 7) {
                printf("GIT ERROR <%.*s>\n", slen, rp);
            } else {
                //printf("<%.*s>\n", slen, rp);
                printf("%s v%d.%d \"%s\"\n", sha, vmaj, vmin, msg);
            }
            rp = rpe + 1;
        }
    }

    kstr_free(reply);
}
*/


/*
    // task
    reg_kiwi()
        status = non_blocking_cmd_func_forall(cmd, _reg_kiwi)
		    if (WIFEXITED(status) && (exit_status = WEXITSTATUS(status)))
		        retrytime_mins = exit_status;

    non_blocking_cmd_func_forall(cmd, func)
        return status = child_task(_non_blocking_cmd_forall, cmd, func)
    
    child_task(func)
        if (fork())
            // child
            func() -> _non_blocking_cmd_forall(cmd, func)
                result = popen(cmd)
                rv = func(result) -> _reg_kiwi(result)
                                        if (result) ...
                child_exit(rv)
    
        // parent
        while
            waitpid(&status)
        return status
*/

// routine that processes the output of the registration wget command

#define RETRYTIME_KIWISDR_COM		45
//#define RETRYTIME_KIWISDR_COM		1
#define RETRYTIME_KIWISDR_COM_FAIL  3

static int _reg_public(void *param)
{
	nbcmd_args_t *args = (nbcmd_args_t *) param;
	char *sp = kstr_sp(args->kstr);
	if (sp == NULL) {
	    printf("_reg_public: sp == NULL?\n");
	    return 0;   // we've seen this happen
	}
    //printf("_reg_public <%s>\n", sp);

    int status = 0;
    sscanf(sp, "status %d", &status);
    //printf("_reg_public status=%d\n", status);

	return status;
}

int reg_kiwisdr_com_tid;
int reg_kiwisdr_com_status;

bool wakeup_reg_kiwisdr_com(wakeup_reg_e wakeup_reg)
{
    bool woke = false;
    
    if (wakeup_reg == WAKEUP_REG) {
        if (reg_kiwisdr_com_tid) {
            TaskWakeupF(reg_kiwisdr_com_tid, TWF_CANCEL_DEADLINE);
            woke = true;
        }
    } else
    if (wakeup_reg == WAKEUP_REG_STATUS) {
        if (reg_kiwisdr_com_status && reg_kiwisdr_com_tid) {
            TaskWakeupF(reg_kiwisdr_com_tid, TWF_CANCEL_DEADLINE);
            woke = true;
        }
        reg_kiwisdr_com_status = 0;
    }
    
    return woke;
}

static void reg_public(void *param)
{
	char *cmd_p;
	u4_t retrytime_mins;
	
    NET_WAIT_COND("mac", "reg_kiwisdr_com", net.mac_valid);
    char *kiwisdr_com = DNS_lookup_result("reg_kiwisdr_com", "kiwisdr.com", &net.ips_kiwisdr_com);

	while (1) {
        const char *server_url = cfg_string("server_url", NULL, CFG_OPTIONAL);
        if (kiwi_emptyStr(server_url)) server_url = strdup("ERROR");
        //char *server_enc = kiwi_str_encode((char *) server_url);

        const char *admin_email = cfg_string("admin_email", NULL, CFG_OPTIONAL);
        char *email = kiwi_str_encode((char *) admin_email);
        cfg_string_free(admin_email);

        int add_nat = admcfg_true("auto_add_nat")? 1:0;
        int dhcp = admcfg_true("use_static")? 0:1;

        // proxy always uses port 8073
        int server_port = (net.dom_sel == DOM_SEL_REV)? 8073 : net.port_ext;
        int mtu = mtu_v[cfg_int_("ethernet_mtu")];
        int dom_stat = (net.dom_sel == DOM_SEL_REV)? net.proxy_status : (DUC_enable_start? net.DUC_status : -1);
        int rev_auto = admcfg_true("rev_auto")? 1:0;
        const char *admin_user, *admin_host;
        if (rev_auto) {
            admin_user = admcfg_string("rev_auto_user", NULL, CFG_OPTIONAL);
            admin_host = admcfg_string("rev_auto_host", NULL, CFG_OPTIONAL);
        } else {
            admin_user = admcfg_string("rev_user", NULL, CFG_OPTIONAL);
            admin_host = admcfg_string("rev_host", NULL, CFG_OPTIONAL);
        }
        char *user = kiwi_str_encode((char *) admin_user);
        char *host = kiwi_str_encode((char *) admin_host);
        admcfg_string_free(admin_user); admcfg_string_free(admin_host);

	    // done here because updating timer_sec() is sent
        asprintf(&cmd_p, "wget --timeout=30 --tries=2 --inet4-only -qO- "
            "\"%s/php/update.php?"
            "url=http://%s:%d&mac=%s&add_nat=%d&hn=%s&"
            "pub=%s&pvt=%s&"
            "port=%d&dhcp=%d&jq=%d&"
            "email=%s&ver=%d.%d&deb=%d.%d&model=%d&plat=%d&"
            "dom=%d&dom%s&dom_stat=%d&auto=%d&user=%s&host=%s&"
            "dna=%08x%08x&apu=%d&mtu=%d&serno=%d&reg=%d&vr=%x&up=%d"
            "\" 2>&1",
            kiwisdr_com,
            server_url, server_port, net.mac, add_nat, kiwi_str_encode_static(net.hostname),
            net.pub_valid? net.ip_pub : "not_valid", net.pvt_valid? net.ip_pvt : "not_valid",
            net.use_ssl? net.port_http_local : net.port, dhcp, kiwi_file_exists("/usr/bin/jq"),
            email, version_maj, version_min, debian_maj, debian_min, kiwi.model, kiwi.platform,
            net.dom_sel, dom_type_s[net.dom_sel], dom_stat, rev_auto, user, host,
            PRINTF_U64_ARG(net.dna), admin_pwd_unsafe(),
            mtu, kiwi.serno, kiwi.isPublic, kiwi.vr, timer_sec()
            );
    
		bool server_enabled = (!down && admcfg_true("server_enabled"));
        bool send_deregister = false;
        static bool last_reg;
        if (last_reg && !kiwi.isPublic) {   // reg=1 => reg=0 transition
            printf("REG: deregister\n");
            send_deregister = true;
        }
        if (!last_reg && kiwi.isPublic) {   // reg=0 => reg=1 transition
            printf("REG: register\n");
        }
        last_reg = kiwi.isPublic;

        if (send_deregister || (server_enabled && kiwi.isPublic)) {
            if (kiwi_reg_debug)
                printf("%s\n", cmd_p);

            retrytime_mins = RETRYTIME_KIWISDR_COM;
		    int status = non_blocking_cmd_func_forall("kiwi.register", cmd_p, _reg_public, retrytime_mins, POLL_MSEC(1000));
		    if (WIFEXITED(status)) {
		        int exit_status = WEXITSTATUS(status);
                reg_kiwisdr_com_status = exit_status? exit_status : 1;      // for now just indicate that it completed
                if (kiwi_reg_debug) {
                    printf("reg_kiwisdr_com reg_kiwisdr_com_status=0x%x\n", reg_kiwisdr_com_status);
                }
		    }
		} else {
		    reg_kiwisdr_com_status = 0;
		    retrytime_mins = RETRYTIME_KIWISDR_COM_FAIL;    // check frequently for registration to be re-enabled
		}

		kiwi_asfree(cmd_p);
		//kiwi_ifree(server_enc, "server_enc");
        cfg_string_free(server_url);
        kiwi_ifree(user, "user"); kiwi_ifree(host, "host");
        kiwi_ifree(email, "email");
        
        if (kiwi_reg_debug) printf("reg_kiwisdr_com TaskSleepSec(min=%d)\n", retrytime_mins);
		TaskSleepSec(MINUTES_TO_SEC(retrytime_mins));
	}
}

void file_GET(void *param)
{
    if (kiwi_file_exists("/root/" REPO_NAME "/unix_env/reflash_delay_update")) {
        lprintf("file_GET: due to recent re-flash, file update on restart delayed until update window\n");
        kiwi.allow_admin_conns = true;
        return;
    }

    // called from _update_task() or check_for_update()
	bool download_diff_restart = ((int) FROM_VOID_PARAM(param) == FILE_DOWNLOAD_DIFF_RESTART);
	
	// called from services_start() below
	bool download_reload = !download_diff_restart;
	
	lprintf("file_GET: running, %s..\n", download_diff_restart? "download/diff/restart only" : "download/diff/update-or-use-previous");
    bool restart = false;
	
	
	// IP blacklist
	
	bool ip_blacklist_auto_download = admcfg_true("ip_blacklist_auto_download");
    
    if (ip_blacklist_auto_download) {
        restart |= ip_blacklist_get(download_diff_restart);
    } else
    
    // simply use the list we already have (if any)
    if (download_reload && !ip_blacklist_auto_download) {
        ip_blacklist_init();
        kiwi.allow_admin_conns = true;
    }
    
    
    // DX community database
    restart |= dx_community_get(download_diff_restart);
    
    
    if (restart) {
        lprintf("file_GET: RESTARTING...\n");
        kiwi_exit(0);
    }
}

void services_start()
{
    // Because these run early on child_task() doesn't have to be used to avoid excessive task pauses.
    // This is good, because otherwise shared memory would have to be used to communicate with
    // the child tasks as it does with led_task.
	CreateTask(pvt_NET, 0, SERVICES_PRIORITY);
	CreateTask(pub_NET, 0, SERVICES_PRIORITY);
	CreateTask(get_TZ, 0, SERVICES_PRIORITY);
    kiwi.proxy_task_tid = CreateTask(proxy_task, 0, SERVICES_PRIORITY);
	CreateTask(misc_NET, 0, SERVICES_PRIORITY);

    if (snr_meas) SNR_meas_tid = CreateTaskF(SNR_meas, 0, SERVICES_PRIORITY, CTF_NO_LOG);
	//CreateTask(git_commits, 0, SERVICES_PRIORITY);

    led_task_start();

    reg_kiwisdr_com_tid = CreateTask(reg_public, 0, SERVICES_PRIORITY);
    CreateTask(file_GET, FILE_DOWNLOAD_RELOAD, SERVICES_PRIORITY);
    
    // call package init routines
    pkgs_init();
}
