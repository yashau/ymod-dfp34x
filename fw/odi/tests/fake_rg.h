/* RG's fake (fake_rg.c): what its unit tests set and read. */
#ifndef ODI_FAKE_RG_H
#define ODI_FAKE_RG_H

struct fake_rg {
	int acl_gone; /* 1: the trap at RG ACL index 0 is gone; 2: every ACL ($FAKE_RG_ACL_GONE);
		       * 3: every find answers a QoS rule at index INT32_MAX */
	int find_last; /* RG storm and interface finds answer index INT32_MAX */
	int wan_intf; /* the interface find has a WAN interface at index 1 */
	/* pf_rg.ko was loaded ($ODI_RUN_DIR/fake-pf_rg for later processes): a
	 * raw switch ACL entry add then answers RT_ERR_FAILED, which the socket
	 * turns into EPERM */
	int pf_rg;
};

extern struct fake_rg fake_rg;

#endif
