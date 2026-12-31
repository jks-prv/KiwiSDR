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
#include "test.h"
#include "mem.h"
#include "misc.h"
#include "timer.h"
#include "web.h"
#include "coroutines.h"
#include "mongoose.h"
#include "nbuf.h"
#include "cfg.h"
#include "net.h"
#include "rx_util.h"

#include <string.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <ifaddrs.h>

//#define IPV6_TEST

// determine all possible IPv4, IPv4-mapped IPv6 and IPv6 addresses on local network interfaces
bool find_local_IPs(int retry)
{
    if (retry) {
        net.ip4_valid = net.ip4LL = net.ip4_6_valid = net.ip6LL_valid = false;
        net.ip6_valid = 0;
        net.pvt_valid = IPV_NONE;
    }
    
	int i, j;
	struct ifaddrs *ifaddr, *ifa;
	scall("getifaddrs", getifaddrs(&ifaddr));
	
    for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr == NULL)
            continue;
        
        int family = ifa->ifa_addr->sa_family;
        int flags = ifa->ifa_flags;
        net_dprintf("getifaddrs: IF %s fam=%d(%s) flags=0x%x%s%s | ", ifa->ifa_name,
            family, (family == AF_INET)? "ipv4" : ((family == AF_INET6)? "ipv6" : "other"),
            flags, (flags & IFF_UP)? " UP":"", (flags & IFF_RUNNING)? " RUNNING":"");

        if (family != AF_INET && family != AF_INET6) {
            net_dprintf2("BAD: family\n");
            continue;
        }
        
        //bool is_eth0 = kiwi_str_begins_with(ifa->ifa_name, "eth0");
        // require IFF_RUNNING for eth0 interface because of problems we've seen where
        // eth0 is marked IFF_UP without the cable connected!
        // But, decided don't want to do this because of possible side-effects.
        // Instead, add an option to admin security tab that disables local network check.
        //if ((is_eth0 && (!(flags & IFF_UP) || !(flags & IFF_RUNNING))) ||
        //    (!is_eth0 && !(flags & IFF_UP))) {
        //    net_dprintf2("BAD: not UP (eth0: and RUNNING)\n");
        
        if (!(flags & IFF_UP)) {
            net_dprintf2("BAD: not UP\n");
            continue;
        }

        if (strcmp(ifa->ifa_name, "lo") == 0 || kiwi_str_begins_with(ifa->ifa_name, "usb") || kiwi_str_begins_with(ifa->ifa_name, "SoftAp")) {
            net_dprintf2("BAD: IF\n");
            continue;
        }

        bool is_ipv4LL = (kiwi_str_ends_with(ifa->ifa_name, ":avahi") != NULL);
        
        net_dprintf2("OK\n");

        char *ip_pvt;
        socklen_t salen;
        bool multiple = false;

        if (family == AF_INET) {
            if (!net.ip4_valid) {
                kiwi_asfree(net.ip4_if_name);
                net.ip4_if_name = strdup(ifa->ifa_name);
                struct sockaddr_in *sin = (struct sockaddr_in *) (ifa->ifa_addr);
                net.ip4_pvt = INET4_NTOH(* (u4_t *) &sin->sin_addr);
                ip_pvt = net.ip4_pvt_s;
                salen = sizeof(struct sockaddr_in);
                sin = (struct sockaddr_in *) (ifa->ifa_netmask);
                net.netmask4 = INET4_NTOH(* (u4_t *) &sin->sin_addr);
                net_dprintf("IF IPv4 0x%08x /%d 0x%08x %s\n", net.ip4_pvt,
                    inet4_nm_bits(net.netmask4), net.netmask4, net.ip4_if_name);
            
                // FIXME: if ip4LL, because a DHCP server wasn't responding, need to periodically reprobe
                // for when it comes back online
                if (is_ipv4LL) net.ip4LL = true;

                #ifdef IPV6_TEST
                #else
                    net.ip4_valid = true;
                #endif
            } else {
                multiple = true;
                net_dprintf("BAD: MULTIPLE ipv4 ADDRESS\n");
            }
        } else {
            struct sockaddr_in6 *sin6;
            sin6 = (struct sockaddr_in6 *) (ifa->ifa_addr);
            u1_t *a = (u1_t *) &(sin6->sin6_addr);
            sin6 = (struct sockaddr_in6 *) (ifa->ifa_netmask);
            u1_t *m = (u1_t *) &(sin6->sin6_addr);

            if (is_inet4_map_6(a)) {
                if (!net.ip4_6_valid) {
                    kiwi_asfree(net.ip4_6_if_name);
                    net.ip4_6_if_name = strdup(ifa->ifa_name);
                    net.ip4_6_pvt = INET4_NTOH(* (u4_t *) &a[12]);
                    ip_pvt = net.ip4_6_pvt_s;
                    salen = sizeof(struct sockaddr_in);
                    net.netmask4_6 = INET4_NTOH(* (u4_t *) &m[12]);
                    net_dprintf("IF IPv4_6 0x%08x /%d 0x%08x %s\n", net.ip4_6_pvt,
                        inet4_nm_bits(net.netmask4_6), net.netmask4_6, net.ip4_6_if_name);
                    net.ip4_6_valid = true;
                } else {
                    multiple = true;
                    net_dprintf("BAD: MULTIPLE ipv4_6 ADDRESS\n");
                }
            } else {
                if (a[0] == 0xfe && a[1] == 0x80) {
                    if (!net.ip6LL_valid) {
                        kiwi_asfree(net.ip6LL_if_name);
                        net.ip6LL_if_name = strdup(ifa->ifa_name);
                        memcpy(net.ip6LL_pvt, a, sizeof(net.ip6LL_pvt));
                        ip_pvt = net.ip6LL_pvt_s;
                        salen = sizeof(struct sockaddr_in6);
                        memcpy(net.netmask6LL, m, sizeof(net.netmask6LL));
                        net_dprintf("IF IPv6 LINK-LOCAL /%d %s\n", inet6_nm_bits(net.netmask6LL), net.ip6LL_if_name);
                        net.ip6LL_valid = true;
                    } else {
                        multiple = true;
                        net_dprintf("BAD: MULTIPLE ip6LL ADDRESS\n");
                    }
                } else
                if (net.ip6_valid < N_IPV6) {
                    i = net.ip6_valid;
                    if (i == 0) {
                        kiwi_asfree(net.ip6_if_name);
                        net.ip6_if_name = strdup(ifa->ifa_name);
                    }
                    memcpy(net.ip6_pvt[i], a, sizeof(net.ip6_pvt[0]));
                    ip_pvt = net.ip6_pvt_s[i];
                    salen = sizeof(struct sockaddr_in6);
                    memcpy(net.netmask6[i], m, sizeof(net.netmask6[0]));
                    net_dprintf("IF IPv6 #%d /%d %s ", i, inet6_nm_bits(net.netmask6[i]), net.ip6_if_name);
		            for (j=0; j < 16; j++) net_dprintf2("%02x:", net.ip6_pvt[i][j]);
		            net_dprintf2("\n");
    
                    #ifdef IPV6_TEST
                        net.netmask6[i][8] = 0xff;
                    #endif
                    
                    net.ip6_valid++;
                } else {
                    multiple = true;
                    net_dprintf("BAD: TOO MANY ipv6 ADDRESSES\n");
                }
            }
        }
        
        if (multiple) continue;
        
        int rc = getnameinfo(ifa->ifa_addr, salen, ip_pvt, NET_ADDRSTRLEN, NULL, 0, NI_NUMERICHOST);
        if (rc != 0) {
            net_printf("getnameinfo() failed: %s, fam=%d %s\n", ifa->ifa_name, family, gai_strerror(rc));
            continue;
        }
    }
	
    net_printf("ip4_valid=%d ip4_6_valid=%d ip6_valid=%d ip6LL_valid=%d\n",
        net.ip4_valid, net.ip4_6_valid, net.ip6_valid, net.ip6LL_valid);

	if (net.ip4_valid) {
		net.nm_bits4 = inet4_nm_bits(net.netmask4);
		net_printf("private IPv4 <%s> 0x%08x /%d 0x%08x %s\n", net.ip4_pvt_s, net.ip4_pvt,
			net.nm_bits4, net.netmask4, net.ip4_if_name);
	}

	if (net.ip4_6_valid) {
		net.nm_bits4_6 = inet4_nm_bits(net.netmask4_6);
		net_printf("private IPv4_6 <%s> 0x%08x /%d 0x%08x %s\n", net.ip4_6_pvt_s, net.ip4_6_pvt,
			net.nm_bits4_6, net.netmask4_6, net.ip4_6_if_name);
	}

	for (i = 0; i < net.ip6_valid; i++) {
		net.nm_bits6[i] = inet6_nm_bits(net.netmask6[i]);
		net_printf("private IPv6 #%d <%s> ", i, net.ip6_pvt_s[i]);
		for (j=0; j < 16; j++) lprintf("%02x:", net.ip6_pvt[i][j]);
		lprintf(" /%d ", net.nm_bits6[i]);
		for (j=0; j < 16; j++) lprintf("%02x:", net.netmask6[i][j]);
		lprintf(" %s\n", net.ip6_if_name);
	}

	if (net.ip6LL_valid) {
		net.nm_bits6LL = inet6_nm_bits(net.netmask6LL);
		net_printf("private IPv6 LINK-LOCAL <%s> /%d ", net.ip6LL_pvt_s, net.nm_bits6LL);
		for (i=0; i < 16; i++) lprintf("%02x:", net.netmask6LL[i]);
		lprintf(" %s\n", net.ip6LL_if_name);
	}

	// assign net.ip_pvt & net.nm_bits in priority order, IPV4 first
	if (net.ip4_valid) {
		net.ip_pvt = net.ip4_pvt_s;
		net.nm_bits = net.nm_bits4;
	} else
	if (net.ip4_6_valid) {
		net.ip_pvt = net.ip4_6_pvt_s;
		net.nm_bits = net.nm_bits4_6;
	} else
	if (net.ip6_valid) {
		net.ip_pvt = net.ip6_pvt_s[0];
		net.nm_bits = net.nm_bits6[0];
	} else
	if (net.ip6LL_valid) {
		net.ip_pvt = net.ip6LL_pvt_s;
		net.nm_bits = net.nm_bits6LL;
	}

	freeifaddrs(ifaddr);
    net_dprintf("RTN ip4_valid=%d ip4_6_valid=%d ip6_valid=%d ip6LL_valid=%d\n",
        net.ip4_valid, net.ip4_6_valid, net.ip6_valid, net.ip6LL_valid);
	return (net.ip4_valid || net.ip4_6_valid || net.ip6_valid || net.ip6LL_valid);
}


// Find all possible client IP addresses, IPv4 or IPv6, and compare against all our
// server IPv4 or IPv6 addresses on the local network interfaces looking for a local network match.

isLocal_t isLocal_if_ip(conn_t *conn, char *remote_ip_s, const char *log_prefix)
{
	int i, rc;
	
	struct addrinfo *res, *rp, hint;
	
	// So it seems getaddrinfo() doesn't work as we expect for IPv4 addresses.
	// If a remote (client) host has both IPv4 and IPv6 addresses then you might expect
	// getaddrinfo() to return an ai_family == AF_INET in the results list.
	//
	// But it doesn't IF the library of Internet address handling routines OR the network stack has
	// decided we are using IPv6 addresses locally on the server! This happens because we now always use
	// an IPv6 address when we specify the server listening port, i.e. [::]:8073 in web.c
	// No matter what combination of "hints" flags we give the IPv4 entries always come
	// back as "IPv4-mapped IPv6", i.e. ai_family == AF_INET6. So we must parse this case to decode
	// the IPv4-mapped address.

	#ifdef IPV6_TEST
		remote_ip_s = (char *) "fe80:0000:0000:0000:beef:feed:cafe:babe";
	#endif

	/*
	if (log_prefix) printf("%s isLocal_if_ip: remote_ip_s=%s AF_INET=%d AF_INET6=%d IPPROTO_TCP=%d IPPROTO_UDP=%d\n",
		log_prefix, remote_ip_s, AF_INET, AF_INET6, IPPROTO_TCP, IPPROTO_UDP);
	if (log_prefix) printf("%s isLocal_if_ip: AI_V4MAPPED=0x%02x AI_ALL=0x%02x AI_ADDRCONFIG=0x%02x AI_NUMERICHOST=0x%02x AI_PASSIVE=0x%02x\n",
		log_prefix, AI_V4MAPPED, AI_ALL, AI_ADDRCONFIG, AI_NUMERICHOST, AI_PASSIVE);
	*/
	
	memset(&hint, 0, sizeof(hint));
	hint.ai_flags = AI_V4MAPPED | AI_ALL;
	hint.ai_family = AF_UNSPEC;
	
	rc = getaddrinfo(remote_ip_s, NULL, &hint, &res);
	if (rc != 0) {
		if (log_prefix) clprintf(conn, "%s isLocal_if_ip: getaddrinfo %s FAILED %s\n", log_prefix, remote_ip_s, gai_strerror(rc));
		return IS_NOT_LOCAL;
	}
	
	bool is_local = false;
	isLocal_t isLocal = IS_NOT_LOCAL;
	bool have_server_local = false, client4_no_server4_or_4_6 = false, client4_6_no_server4_6 = false, client6_no_server6 = false;
	int check = 0, n;

	for (rp = res, n=0; rp != NULL && isLocal != IS_LOCAL; rp = rp->ai_next, n++) {

		union socket_address {
			struct sockaddr sa;
			struct sockaddr_in sin;
			struct sockaddr_in6 sin6;
		} sa, *s;
		
		s = &sa;
		struct sockaddr *sa_p = &s->sa;
		socklen_t salen;
		int family = rp->ai_family;
		sa_p->sa_family = family;
		int proto = rp->ai_protocol;

		//if (log_prefix) printf("%s isLocal_if_ip: AI%d flg=0x%x fam=%d socktype=%d proto=%d addrlen=%d\n",
		//	log_prefix, n, rp->ai_flags, family, rp->ai_socktype, rp->ai_protocol, rp->ai_addrlen);

		if (proto != IPPROTO_TCP)
			continue;

		struct sockaddr_in *sin;
		struct sockaddr_in6 *sin6;
		
		if (family == AF_INET) {
			sin = (struct sockaddr_in *) (rp->ai_addr);
			s->sin = *sin;
			salen = sizeof(struct sockaddr_in);
			check++;
		} else
		if (family == AF_INET6) {
			sin6 = (struct sockaddr_in6 *) (rp->ai_addr);
			s->sin6 = *sin6;
			salen = sizeof(struct sockaddr_in6);
			check++;
		} else
			continue;
		
		// get numeric name string for this address
		char ip_client_s[NET_ADDRSTRLEN];
		ip_client_s[0] = 0;
		rc = getnameinfo(sa_p, salen, ip_client_s, NET_ADDRSTRLEN, NULL, 0, NI_NUMERICHOST);
		if (rc != 0) {
			if (log_prefix) clprintf(conn, "%s isLocal_if_ip: getnameinfo() failed: %s\n", log_prefix, gai_strerror(rc));
			continue;
		}
		
		if (log_prefix) cprintf(conn, "%s isLocal_if_ip: flg=0x%x fam=%d socktype=%d proto=%d addrlen=%d %s/%s\n",
			log_prefix, rp->ai_flags, family, rp->ai_socktype, rp->ai_protocol, rp->ai_addrlen, ip_client_s, conn->remote_ip);

		// do local network check depending on type of client address: IPv4, IPv4-mapped IPv6, IPv6 or IPv6LL
		u4_t ip_server, ip_client;
		u1_t *ip_server6, *ip_client6;
		const char *ips_type;
		char *ip_server_s;
		u4_t nm_bits, netmask;
		u1_t *netmask6;
        bool local = false;
		int ip6_n = 0;

        do {
        
            bool ipv4_test = false;
            if (family == AF_INET) {
                ip_client = INET4_NTOH(* (u4_t *) &sin->sin_addr);

                if (net.ip4_valid) {
                    ips_type = "IPv4";
                    ip_server = net.ip4_pvt;
                    ip_server_s = net.ip4_pvt_s;
                    netmask = net.netmask4;
                    have_server_local = true;
                } else
                if (net.ip4_6_valid) {
                    ips_type = "IPv4_6";
                    ip_server = net.ip4_6_pvt;
                    ip_server_s = net.ip4_6_pvt_s;
                    netmask = net.netmask4_6;
                    have_server_local = true;
                } else {
                    if (log_prefix) clprintf(conn, "%s isLocal_if_ip: IPv4 client, but no server IPv4/IPv4_6\n", log_prefix);
                        client4_no_server4_or_4_6 = true;
                    continue;
                }

                nm_bits = inet4_nm_bits(netmask);
                ipv4_test = true;
            } else

            if (family == AF_INET6) {
                u1_t *a = (u1_t *) &sin6->sin6_addr;

                // detect IPv4-mapped IPv6 (::ffff:a.b.c.d/96)
                if (is_inet4_map_6(a)) {
                    ip_client = INET4_NTOH(* (u4_t *) &a[12]);
                
                    if (net.ip4_6_valid) {
                        ips_type = "IPv4_6";
                        ip_server = net.ip4_6_pvt;
                        ip_server_s = net.ip4_6_pvt_s;
                        netmask = net.netmask4_6;
                        have_server_local = true;
                    } else
                    if (net.ip4_valid) {
                        ips_type = "IPv4";
                        ip_server = net.ip4_pvt;
                        ip_server_s = net.ip4_pvt_s;
                        netmask = net.netmask4;
                        have_server_local = true;
                    } else {
                        if (log_prefix) clprintf(conn, "%s isLocal_if_ip: IPv4_6 client, but no server IPv4 or IPv4_6\n", log_prefix);
                        client4_6_no_server4_6 = true;
                        continue;
                    }
                    
                    nm_bits = inet4_nm_bits(netmask);
                    ipv4_test = true;
                } else {
                    if (net.ip6_valid) {
                        ip_client6 = a;
                        ips_type = "IPv6";
                        ip_server6 = net.ip6_pvt[ip6_n];
                        ip_server_s = net.ip6_pvt_s[ip6_n];
                        netmask6 = net.netmask6[ip6_n];
                        nm_bits = inet6_nm_bits(netmask6);
                        have_server_local = true;
                        ip6_n++;
                        if (ip6_n >= net.ip6_valid) ip6_n = 0;
                    } else
                    if (net.ip6LL_valid) {
                        ip_client6 = a;
                        ips_type = "IPv6LL";
                        ip_server6 = net.ip6LL_pvt;
                        ip_server_s = net.ip6LL_pvt_s;
                        netmask6 = net.netmask6LL;
                        nm_bits = inet6_nm_bits(netmask6);
                        have_server_local = true;
                    } else {
                        if (log_prefix) clprintf(conn, "%s isLocal_if_ip: IPv6 client, but no server IPv6\n", log_prefix);
                        client6_no_server6 = true;
                        continue;
                    }
                }
            }
        
            // This makes the critical assumption that an ip_client coming from "outside" the
            // local subnet could never match with a local subnet address.
            // i.e. that local address space is truly un-routable across the internet or local subnet.
        
            #define IPV4_LOOPBACK 0x7f000001
            u1_t ipv6_loopback[16] = { 0,0,0,0,0,0,0,1 };
        
            if (ipv4_test) {
                local = (
                    ((ip_client & netmask) == (ip_server & netmask))
                    /* || (ip_client == IPV4_LOOPBACK) */
                );
                
                // NB: we print conn->remote_ip because remote_ip_s will be 127.0.0.1 for proxied Kiwis.
                // But we NEVER test local network matching against it since it can be spoofed (a proxied Kiwi can never be local anyway).
                if (log_prefix) clprintf(conn, "%s isLocal_if_ip: %s IPv4/4_6 remote_ip %s/%s ip_client %s/0x%08x ip_server[%s] %s/0x%08x nm /%d 0x%08x\n",
                    log_prefix, local? "TRUE":"FALSE", remote_ip_s, conn->remote_ip, ip_client_s, ip_client, ips_type, ip_server_s, ip_server, nm_bits, netmask);
            } else {
                local = true;
                for (i=0; i < 16; i++) {
                    bool match = ((ip_client6[i] & netmask6[i]) == (ip_server6[i] & netmask6[i]));
                    if (!match)
                        local = false;
                    #if 0
                        if (ip6_n) {
                            net_dprintf2("NET DEBUG %s %d %c c=%02x s=%02x nm=%02x\n", ips_type, i, match? 'T':'F', ip_client6[i], ip_server6[i], netmask6[i]);
                        } else {
                            net_dprintf2("NET DEBUG %s %d %c c=%02x s=%02x nm=%02x\n", ips_type, i, match? 'T':'F', ip_client6[i], ip_server6[i], netmask6[i]);
                        }
                    #endif
                }
                /*
                if (!local) for (i=0; i < 16; i++) {
                    local = (ip_client6[i] == ipv6_loopback[i]);
                    if (local == false)
                        break;
                }
                */
                if (log_prefix) clprintf(conn, "%s isLocal_if_ip: %s IPv6 remote_ip %s/%s ip_client %s ip_server[%s] %s nm /%d\n",
                    log_prefix, local? "TRUE":"FALSE", remote_ip_s, conn->remote_ip, ip_client_s, ips_type, ip_server_s, nm_bits);
            }
		
		} while (ip6_n && local == false);      // more ipv6 addresses to check
		
		if (local) isLocal = IS_LOCAL;
	}
	
	if (res != NULL) freeaddrinfo(res);

	if (res == NULL || check == 0) {
		if (log_prefix) clprintf(conn, "%s isLocal_if_ip: getaddrinfo %s NO CLIENT RESULTS?\n", log_prefix, remote_ip_s);
		return IS_NOT_LOCAL;
	}
	
    if (client4_no_server4_or_4_6 || client4_6_no_server4_6 || client6_no_server6) isLocal = NO_LOCAL_MIXED_IP;
    else
    if (!have_server_local) isLocal = NO_LOCAL_IF;
    hprintf(H_BLUE, "isLocal_if_ip have_server_local=%d client4_no_server4_or_4_6=%d client4_6_no_server4_6=%d client6_no_server6=%d\n",
        have_server_local, client4_no_server4_or_4_6, client4_6_no_server4_6, client6_no_server6);

	return isLocal;
}

bool inet4_d_valid(int a, int b, int c, int d, int port)
{
    bool ok = true;
    if (port >= 0 && (port < 1024 || port > 65535))
        ok = false;
    else
    if (!RANGE(a,0,255) || !RANGE(b,0,255) || !RANGE(c,0,255) || !RANGE(d,0,255))
        ok = false;
    return ok;
}

// be very strict about content of inet4_str
u4_t inet4_d2h_strict(char *inet4_str, bool *error, u1_t *ap, u1_t *bp, u1_t *cp, u1_t *dp, bool debug)
{
    if (error != NULL) *error = false;
	int n, sl;
	u4_t a, b, c, d, nm = 32;

	if (kiwi_emptyStr(inet4_str))
	    goto err;
	
	sl = strlen(inet4_str);
	int consumed;   // guard against presence of any junk at the end
    n = sscanf(inet4_str, "::ffff:%u.%u.%u.%u%n", &a, &b, &c, &d, &consumed);   // IPv4-mapped address
    if (n != 4 || consumed != sl) {
        if (inet4_str[0] != '+' && !isdigit(inet4_str[0])) {    // '+' is whitelist override indicator
            goto err;
        }
        n = sscanf(inet4_str, "%u.%u.%u.%u/%u%n", &a, &b, &c, &d, &nm, &consumed);
        if (n != 5 || consumed != sl) {
            n = sscanf(inet4_str, "%u.%u.%u.%u%n", &a, &b, &c, &d, &consumed);
            if (n != 4 || consumed != sl) {
                goto err;  // IPv6 or invalid
            }
            nm = 32;
        }
	}
	if (a > 255 || b > 255 || c > 255 || d > 255 || nm > 32)
	    goto err;
	if (debug) hprintf(H_GREEN, "inet4_d2h_strict: accepted \"%s\"\n", inet4_str);

    if (ap) *ap = a & 255;
    if (bp) *bp = b & 255;
    if (cp) *cp = c & 255;
    if (dp) *dp = d & 255;
	return INET4_DTOH(a, b, c, d);

err:
    if (debug) hprintf(H_RED, "WARNING inet4_d2h_strict: BAD inet4_str \"%s\"\n", inet4_str);
    if (error != NULL) *error = true;
    return 0;
}

void inet4_h2d(u4_t inet4, u1_t *ap, u1_t *bp, u1_t *cp, u1_t *dp)
{
    if (ap != NULL) *ap = bf(inet4, 31, 24);
    if (bp != NULL) *bp = bf(inet4, 23, 16);
    if (cp != NULL) *cp = bf(inet4, 15,  8);
    if (dp != NULL) *dp = bf(inet4,  7,  0);
}

char *inet4_h2s(u4_t inet4, int port, int which)
{
    u1_t a,b,c,d;
    inet4_h2d(inet4, &a,&b,&c,&d);
    if (port < 0)
        return stnprintf(which, "%u.%u.%u.%u", a,b,c,d);
    else
        return stnprintf(which, "%u.%u.%u.%u:%d", a,b,c,d, port);
}

// ::ffff:a.b.c.d/96
bool is_inet4_map_6(u1_t *a)
{
	int i;
	for (i = 0; i < 10; i++) {
		if (a[i] != 0)
			break;
	}
	if (i == 10 && a[10] == 0xff && a[11] == 0xff)
		return true;

	return false;
}

// be very strict about content of inet6_str
bool is_valid_ipv6_strict(char *inet6_str, bool *is_local, bool *is_loopback)
{
    if (is_local) *is_local = false;
    if (is_loopback) *is_loopback = false;
    if (kiwi_emptyStr(inet6_str)) return false;

    // The glibc version of inet_pton() considers the entire sting, so junk after a valid ip
    // will cause failure. But because this may not always be the case double check by using
    // the scanf() check below to look for whitespace + junk after string.
    struct in6_addr addr;
    if (inet_pton(AF_INET6, inet6_str, &addr) != 1)
        return false;

    // detects whitespace + junk after
    int sl = strlen(inet6_str);
    int consumed = 0;
    if (sscanf(inet6_str, "%*s%n", &consumed) != 0 || consumed != sl) {
        hprintf(H_RED, "WARNING is_valid_ipv6_strict: BAD inet6_str \"%s\"\n", inet6_str);
        return false;
    }
    
    bool local = ((addr.s6_addr[0] & 0xfe) == 0xfc);    // fc00::/7
    local = local || IN6_IS_ADDR_LINKLOCAL(&addr);      // fe80::/10
    if (is_local) *is_local = local;
    if (is_loopback) *is_loopback = IN6_IS_ADDR_LOOPBACK(&addr);
    return true;
}

#ifdef TEST_IP_PARSE_STRICT

#define TEST_inet4_d2h_strict(ip_s) \
    inet4_d2h_strict((char *) ip_s, &err, NULL, NULL, NULL, NULL, DEBUG_TRUE); \
    printf("TEST_inet4_d2h_strict \"" ip_s "\" err=%d\n\n", err);

#define TEST_is_valid_ipv6_strict(ip_s) \
    valid = is_valid_ipv6_strict((char *) ip_s); \
    printf("TEST_is_valid_ipv6_strict \"" ip_s "\" valid=%d\n\n", valid);

void ip_test_parse_strict()
{
    bool valid, err;
    TEST_inet4_d2h_strict("1.2.3.4");
    TEST_inet4_d2h_strict("1.2.3.4/24");
    TEST_inet4_d2h_strict("+1.2.3.4/24");
    TEST_inet4_d2h_strict("1.2.3.4/33");
    TEST_inet4_d2h_strict("x1.2.3.4/24");
    TEST_inet4_d2h_strict("1.2.3.4\"junk");
    TEST_inet4_d2h_strict("1.2.3.4/24\"junk");

    TEST_is_valid_ipv6_strict("fe80::1");
    TEST_is_valid_ipv6_strict("::1");
    TEST_is_valid_ipv6_strict("::ffff:1.2.3.4");
    TEST_is_valid_ipv6_strict("::ffff:1.2.3.4/24");
    TEST_is_valid_ipv6_strict("fe80::1zzz");
    TEST_is_valid_ipv6_strict("fe80::1 ");
    TEST_is_valid_ipv6_strict("x fe80::1");
}
#endif

int inet4_nm_bits(u4_t nm)
{
	int i;

    for (i=0; i < 32; i++) {
        if (nm & (1U << i))
            break;
    }
    return 32 - i;
}

int inet6_nm_bits(u1_t *nm)
{
	int i, b;

    for (b = 15; b >= 0; b--) {
        u1_t nm_ = nm[b];
        if (nm_) {
            for (i=0; i < 8; i++) {
                if (nm_ & (1U << i))
                    break;
            }
            if (i < 8)
                break;
        } else
            continue;
    }

    if (b > 0) return (128 - ((15-b)*8 + i));
    return 0;
}

bool isLocal_ip(char *ip_str, bool *is_loopback, u4_t *ipv4, bool *error, bool *kiwisdr_com)
{
    bool is_local;
    if (is_loopback) *is_loopback = false;
    if (ipv4) *ipv4 = 0;
    if (error) *error = false;
    if (kiwisdr_com) *kiwisdr_com = false;
    bool err = false;
    u4_t ip = inet4_d2h_strict(ip_str, &err);
    
    if (!err) {
        // ipv4
        bool is_loop = ((ip & 0xff000000) == INET4_DTOH(127,0,0,0));    // 127.0.0.0/8
        if (is_loopback) *is_loopback = is_loop;
        
        if (kiwisdr_com) {
            *kiwisdr_com =
                ip_match(ip, &net.ips_kiwisdr_com) ||
                ip_match(ip, &net.ips_forum_kiwisdr_com) ||
                ip_match(ip, &net.ips_freedv_kiwisdr_com);
        }
        
        is_local = is_loop ||
            (ip >= INET4_DTOH(10,0,0,0) && ip <= INET4_DTOH(10,255,255,255)) ||
            (ip >= INET4_DTOH(172,16,0,0) && ip <= INET4_DTOH(172,31,255,255)) ||
            (ip >= INET4_DTOH(192,168,0,0) && ip <= INET4_DTOH(192,168,255,255)) ||
            (ip >= INET4_DTOH(169,254,0,0) && ip <= INET4_DTOH(169,254,255,255));   // ipv4 link-local
        
        if (ipv4) *ipv4 = ip;
        return is_local;    // is a local IP (*error set false)
    } else {
        if (!is_valid_ipv6_strict(ip_str, &is_local, is_loopback)) {
            if (error) *error = true;   // ipv4 or ipv6 address has a format error
            return false;
        }
        return is_local;    // *error set previously
    }
    
    return false;   // is not a local IP (*error set false)
}

bool ip_match(u4_t ip, ip_lookup_t *ips)
{
    for (int i = 0; i < ips->n_ips; i++) {
        if (ip == ips->ip[i]) return true;
    }
    return false;
}

bool ip_match_s(const char *ip, ip_lookup_t *ips)
{
    for (int i = 0; i < ips->n_ips; i++) {
        char *needle_ip = ips->ip_list[i];
        bool match = (kiwi_nonEmptyStr(needle_ip) && strstr(ip, needle_ip) != NULL);
        //printf("ipmatch: %s %d=\"%s\" %s\n", ip, i, needle_ip, match? "T":"F");
        if (match) {
            //printf("ipmatch: TRUE\n");
            return true;
        }
    }

    //printf("ipmatch: FALSE\n");
    return false;
}

int DNS_lookup(const char *domain_name, ip_lookup_t *r_ips, const char *ip_backup)
{
    int i, n, status;
    bool err;
    char *cmd_p;
    char **ip_list = r_ips->ip_list;

    asprintf(&cmd_p, "dig +short +noedns +time=2 +tries=2 %s A %s AAAA", domain_name, domain_name);
    //printf("LOOKUP: \"%s\" <%s>\n", domain_name, cmd_p);
	kstr_t *reply = non_blocking_cmd(cmd_p, &status);
	
	if (reply != NULL && status >= 0 && WEXITSTATUS(status) == 0) {
		char *r_buf;
		str_split_t ips[N_IPS+1];
		n = kiwi_split(kstr_sp(reply), &r_buf, "\n", ips, N_IPS);
		if (n > N_IPS) n = N_IPS;   // don't trust kiwi_split() return value

        for (i = 0; i < n; i++) {
            ip_list[i] = strndup(ips[i].str, NET_ADDRSTRLEN);
            int slen = strlen(ip_list[i]);
            if (ip_list[i][slen-1] == '\n') ip_list[i][slen-1] = '\0';    // remove trailing \n
	        printf("LOOKUP: \"%s\" %s\n", domain_name, ip_list[i]);
	        r_ips->ip[i] = inet4_d2h_strict(ip_list[i], &err);
        }
        
        kiwi_ifree(r_buf, "DNS_lookup");
        r_ips->valid = true;
	} else {
	    if (ip_backup != NULL) {
            ip_list[0] = (char *) ip_backup;
	        r_ips->ip[0] = inet4_d2h_strict(ip_list[0], &err);
            n = 1;
            r_ips->valid = r_ips->backup = true;
            lprintf("WARNING: lookup for \"%s\" failed, using backup IPv4 address %s\n", domain_name, ip_backup);
        } else {
	        printf("LOOKUP: \"%s\" NOT FOUND\n", domain_name);
            n = 0;
        }
	}
	kiwi_asfree(cmd_p);
	kstr_free(reply);
    r_ips->n_ips = n;
	return n;
}

char *DNS_lookup_result(const char *caller, const char *host, ip_lookup_t *ips)
{
    NET_WAIT_COND(caller, "DNS_lookup_result", ips->valid);
    return ips->backup? ips->ip_list[0] : (char *) host;
}

char *ip_remote(struct mg_connection *mc)
{
    return kiwi_skip_over(mc->remote_ip, "::ffff:");
}

#define cif_printf(fmt, ...) \
    lprintf(fmt, ## __VA_ARGS__)

//#define CIF_DEBUG
#ifdef CIF_DEBUG
    #define cif_dprintf(fmt, ...) \
        lprintf(fmt, ## __VA_ARGS__)
#else
    #define cif_dprintf(fmt, ...)
#endif

// We avoid X-Real-IP and X-Forwarded-For spoofing with the following check:
// It is essentially impossible for Internet packets to have a loopback TCP source address.
// The network stack ingress filtering checks this.
// But frpc runs on the local Kiwi and so has a loopback source address by definition.
// So we check for that here before processing any X-* headers.

bool check_if_forwarded(const char *id, struct mg_connection *mc, char *remote_ip, bool *error)
{
    if (error) *error = false;
    bool is_local, is_loopback;
    kiwi_strncpy(remote_ip, ip_remote(mc), NET_ADDRSTRLEN);     // unforwarded
    
    isLocal_ip(remote_ip, &is_loopback);
    if (!is_loopback) {
        cif_dprintf("check_if_forwarded %s, unforwarded NOT LOOPBACK so not from frpc: remote_ip %s\n", id, remote_ip);
        return false;
    }
    
    //#define TEST_FRP_USER_SUPPLIED_X_RIP
    #ifdef TEST_FRP_USER_SUPPLIED_X_RIP
        const char *x_real_ip = "10.1.2.3";
        //const char *x_real_ip = "bad_ip_address";
        const char *x_forwarded_for = "";
    #else
        //#define TEST_X_REAL_IP_INJECTION
        #ifdef TEST_X_REAL_IP_INJECTION
            const char *x_real_ip = "1.1.1.1\"detect_injected_junk_at_the_end";
        #else
            const char *x_real_ip = mg_get_header(mc, "X-Real-IP");
        #endif

        const char *x_forwarded_for = mg_get_header(mc, "X-Forwarded-For");
    #endif

    if (x_real_ip == NULL && x_forwarded_for == NULL) return false;
    cif_dprintf("check_if_forwarded %s: x_real_ip=<%s> x_forwarded_for=<%s>\n", id, x_real_ip, x_forwarded_for);

    char *ip_rip = NULL;
    bool xip_local_or_loopback = false, xip_error = false;
    int xip_scanf = 0;
    if (x_real_ip != NULL) {
        cif_dprintf("check_if_forwarded %s: %s X-Real-IP %s\n", id, remote_ip, x_real_ip);
        xip_scanf = sscanf(x_real_ip, "%" NET_ADDRSTRLEN_S "ms", &ip_rip);
        is_local = isLocal_ip(ip_rip, &is_loopback, NULL, &xip_error);
        xip_local_or_loopback = is_local || is_loopback;
        if (xip_error) {
            cif_printf("check_if_forwarded %s, ERROR: BAD IP ADDR FORMAT? (from %s) X-Real-IP %s\n", id, remote_ip, ip_rip);
        } else
            if (xip_local_or_loopback) {
            cif_printf("check_if_forwarded %s, ERROR: FWD IS LOCAL/LOOPBACK? X-Real-IP %s is_loopback=%d\n", id, ip_rip, is_loopback);
        }
    }

    char *ip_fip = NULL;
    bool xff_local_or_loopback = false, xff_error = false;
    int xff_scanf = 0;
    if (x_forwarded_for != NULL) {
        cif_dprintf("check_if_forwarded %s: %s X-Forwarded-For %s\n", id, remote_ip, x_forwarded_for);
        // take only client ip in case "X-Forwarded-For: client, proxy1, proxy2 ..."
        xff_scanf = sscanf(x_forwarded_for, "%" NET_ADDRSTRLEN_S "m[^, ]", &ip_fip);
        is_local = isLocal_ip(ip_fip, &is_loopback, NULL, &xff_error);
        xff_local_or_loopback = is_local || is_loopback;
        if (xff_error) {
            cif_printf("check_if_forwarded %s, ERROR: BAD IP ADDR FORMAT? (from %s) X-Forwarded-For %s\n", id, remote_ip, ip_fip);
        } else
        if (xff_local_or_loopback) {
            cif_printf("check_if_forwarded %s, ERROR: FWD IS LOCAL/LOOPBACK? X-Forwarded-For %s is_loopback=%d\n", id, ip_fip, is_loopback);
        }
    }

    bool forwarded = false;
    if (xip_error || xip_local_or_loopback || xff_error || xff_local_or_loopback) {
        cif_printf("check_if_forwarded %s, SECURITY: uri=<%s> query=<%s>\n", id, mc->uri, mc->query);
    } else
    if (xff_scanf == 1) {   // prefer X-Forwarded-For over X-Real-IP
        kiwi_strncpy(remote_ip, ip_fip, NET_ADDRSTRLEN);
        forwarded = true;
    } else
    if (xip_scanf == 1) {
        kiwi_strncpy(remote_ip, ip_rip, NET_ADDRSTRLEN);
        forwarded = true;
    }
    cif_dprintf("check_if_forwarded %s: %s remote_ip %s\n", id, forwarded? "FORWARDED" : "UNCHANGED", remote_ip);

    #ifdef TEST_FRP_USER_SUPPLIED_X_RIP
    #else
        #ifdef TEST_X_REAL_IP_INJECTION
        #else
            mg_free_header(x_real_ip);
        #endif
        mg_free_header(x_forwarded_for);
    #endif
    kiwi_asfree(ip_rip); kiwi_asfree(ip_fip);
    return forwarded;
}


// Emulates the client-side (js) of a Kiwi sound/waterfall/extension channel API connection.
// For use by server-side internal connections, e.g. WSPR autorun, FT8 autorun, SNR measurement.

bool internal_conn_setup(u4_t ws, internal_conn_t *iconn, int instance, int port_base, u4_t ws_flags,
    const char *mode, int locut, int hicut, float freq_kHz,
    const char *ident_user, const char *geoloc, const char *client,
    int zoom, float cf_kHz, int min_dB, int max_dB, int wf_speed, int wf_comp)
{
    struct mg_connection *mc_fail, *mcs = NULL, *mcw = NULL, *mce = NULL;
    conn_t *csnd = NULL, *cwf, *cext;
    int local_port = port_base + instance * 3;
    u64_t tstamp = rx_conn_tstamp();
    bool ident_geo_sent = false;
    memset(iconn, 0, sizeof(internal_conn_t));
    
    if (ws & ICONN_WS_SND) {
        mcs = &iconn->snd_mc;
        mc_fail = mcs;
        mcs->connection_param = NULL;
        asprintf((char **) &mcs->uri, "ws/kiwi/%lld/SND", tstamp);
        kiwi_strncpy(mcs->remote_ip, IP4_LOOPBACK_S, NET_ADDRSTRLEN);
        mcs->remote_port = local_port;
        mcs->local_port = net.port;
        //printf("internal_conn_setup: %s SND instance=%d uri=%s port=%d\n", ident_user, instance, mc_fail->uri, mc_fail->remote_port);
        csnd = rx_server_websocket(WS_INTERNAL_CONN, mcs, ws_flags);
        if (csnd == NULL) goto error;
        iconn->csnd = csnd;
        csnd->internal_want_snd = true;
        input_msg_internal(csnd, (char *) "SET auth t=kiwi p=");
        input_msg_internal(csnd, (char *) "SET AR OK in=12000 out=44100");
        input_msg_internal(csnd, (char *) "SET agc=1 hang=0 thresh=-100 slope=6 decay=1000 manGain=50");
        input_msg_internal(csnd, (char *) "SET mod=%s low_cut=%d high_cut=%d freq=%.3f",
            mode, locut, hicut, freq_kHz);
        input_msg_internal(csnd, (char *) "SET ident_user=%s", ident_user);
        if (geoloc) input_msg_internal(csnd, (char *) "SET geoloc=%s", geoloc);
        ident_geo_sent = true;
    }

    if (ws & ICONN_WS_WF) {
        mcw = &iconn->wf_mc;
        mc_fail = mcw;
        mcw->connection_param = NULL;
        asprintf((char **) &mcw->uri, "ws/kiwi/%lld/W/F", tstamp);
        kiwi_strncpy(mcw->remote_ip, IP4_LOOPBACK_S, NET_ADDRSTRLEN);
        mcw->remote_port = local_port + 1;
        mcw->local_port = net.port;
        //printf("internal_conn_setup: %s WF instance=%d uri=%s port=%d\n", ident_user, instance, mc_fail->uri, mc_fail->remote_port);
        cwf = rx_server_websocket(WS_INTERNAL_CONN, mcw, ws_flags);
        if (cwf == NULL) goto error;
        iconn->cwf = cwf;
        cwf->internal_want_wf = true;
        input_msg_internal(cwf, (char *) "SET auth t=kiwi p=");
        input_msg_internal(cwf, (char *) "SET zoom=%d cf=%.3f", zoom, cf_kHz);
        input_msg_internal(cwf, (char *) "SET maxdb=%d mindb=%d", max_dB, min_dB);
        input_msg_internal(cwf, (char *) "SET wf_speed=%d", wf_speed);
        input_msg_internal(cwf, (char *) "SET wf_comp=%d", wf_comp);
        if (!ident_geo_sent) {
            input_msg_internal(cwf, (char *) "SET ident_user=%s", ident_user);
            if (geoloc) input_msg_internal(cwf, (char *) "SET geoloc=%s", geoloc);
            ident_geo_sent = true;
        }
    }

    if (ws & ICONN_WS_EXT) {
        mce = &iconn->ext_mc;
        mc_fail = mce;
        if (csnd == NULL) goto error2;  // i.e. ICONN_WS_SND must be used together with ICONN_WS_EXT
        mce->connection_param = NULL;
        asprintf((char **) &mce->uri, "ws/kiwi/%lld/EXT", tstamp);
        kiwi_strncpy(mce->remote_ip, IP4_LOOPBACK_S, NET_ADDRSTRLEN);
        mce->remote_port = local_port + 2;
        mce->local_port = net.port;
        //printf("internal_conn_setup: %s EXT instance=%d uri=%s port=%d\n", ident_user, instance, mc_fail->uri, mc_fail->remote_port);
        cext = rx_server_websocket(WS_INTERNAL_CONN, mce, ws_flags);
        if (cext == NULL) goto error;
        iconn->cext = cext;
        input_msg_internal(cext, (char *) "SET auth t=kiwi p=");
        input_msg_internal(cext, (char *) "SET ext_switch_to_client=%s first_time=1 rx_chan=%d",
            client, csnd->rx_channel);
    }

    return true;

error:
    //printf("internal_conn_setup: %s couldn't get websocket instance=%d uri=%s port=%d\n",
    //    ident_user, instance, mc_fail->uri, mc_fail->remote_port);
    internal_conn_shutdown(iconn);
    return false;

error2:
    printf("internal_conn_setup: %s need (ICONN_WS_EXT | ICONN_WS_SND) instance=%d uri=%s port=%d\n",
        ident_user, instance, mc_fail->uri, mc_fail->remote_port);
    internal_conn_shutdown(iconn);
    return false;
}

void internal_conn_shutdown(internal_conn_t *iconn)
{
    if (iconn->csnd) rx_server_websocket(WS_MODE_CLOSE, &iconn->snd_mc);
    if (iconn->cwf)  rx_server_websocket(WS_MODE_CLOSE, &iconn->wf_mc);
    if (iconn->cext) rx_server_websocket(WS_MODE_CLOSE, &iconn->ext_mc);
}
