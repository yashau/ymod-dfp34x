/* Runs one of the stock firmware's own programs with a time limit, its
 * output on odi's log. */
#ifndef ODI_TOOL_H
#define ODI_TOOL_H

#include <stdio.h>

/* What starts each line of a tool's output: odi init logs those as
 * information, whatever words are in them. */
#define TOOL_PFX "odi init:   | "

/* The most lines of output logged; past them only their number is. */
#define TOOL_LINES 128

/* Run argv (argv[0] a path) in a process group of its own, stdin
 * /dev/null, and wait for it, at most limit_ms. What it prints on stdout
 * and stderr goes to o a line at a time after TOOL_PFX, without colours
 * and control characters. Past the limit the whole group is killed.
 * Returns the exit status (128 + n: killed by signal n), -ETIMEDOUT, or
 * -errno when it could not be started. */
int tool_run(char *const argv[], int limit_ms, FILE *o);

#endif
