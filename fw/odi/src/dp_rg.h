/* What the tests reach in dp_rg.c besides datapath.h. */
#ifndef ODI_DP_RG_H
#define ODI_DP_RG_H

/* The management trap's action: RT_ACL_TRAP for a file at path holding
 * "2", -1 for "off", otherwise (no path, no file, anything else)
 * RT_ACL_TRAP_TO_PS; only the debug build passes a path. */
int mgmt_trap_action(const char *path);

#endif
