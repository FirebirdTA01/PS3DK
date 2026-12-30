/* check.h - what the sample proves before it plays.  A program of your own does not need it.
 *
 * The port has level 0 meanwhile.  Quit ends a check early; that is no failure. */
#ifndef CHECK_H
#define CHECK_H

/* The library keeps the fractions of a sample while it decodes, vag.c rounds after each one.  For these
 * three sounds that makes up to 19 steps; other sounds have another number.
 * tests/sdk/hello-mstream-vag-limit.c calculates it. */
#define CHECK_MOST  19

typedef struct check_result {
	unsigned compared;            /* samples */
	int      difference;          /* the greatest one, in steps of 1 / 32768 */
	unsigned positions;
} check_result;

/* All three sounds at once, each on its own speaker, for a second: every sample against vag.c, also
 * round the loops; the position of the one without a loop; its end, once.  Returns NULL, or what is wrong. */
const char *check_streams(check_result *r);

/* A plucked note through the echo alone: nothing for 384 ms, then it sounds.  Then silence until the
 * audio port holds nothing else, so that nothing of the checks is heard when it is turned up.  Leaves
 * the dry path of the bus off and the line of the echo empty. */
const char *check_echo(int bus, void *line);

#endif /* CHECK_H */
