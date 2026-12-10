/* hello-control-console-2: console variables.  Game settings live in two
 * groups (one with a namespace); a scripted host prints them, changes them
 * with "set", is refused by a validator and by the numeric validator, and
 * dumps them for tools.  Prints CTLCON2_OK when every step checks out. */
#include <cell/control_console.h>
#include <cell/console/plugins/variable_tracker.h>

#include <stdio.h>
#include <string.h>

static int failures;
#define EXPECT(cond, what)                                                                                             \
	do {                                                                                                               \
		if (!(cond)) {                                                                                                 \
			++failures;                                                                                                \
			printf("CTLCON2 FAIL: %s\n", what);                                                                        \
		}                                                                                                              \
	} while (0)

/* ---- a TTY connection fed by a script ---- */
static const char *const *script;
static int script_next;
static char line[128];
static char last_output[256];

static void tty_write(void *priv, const char *buf, int len)
{
	(void)priv;
	printf("  console> %.*s", len, buf);
	snprintf(last_output, sizeof last_output, "%.*s", len, buf);
}

static int tty_read_line(void *priv, char **buf)
{
	(void)priv;
	if (!script || !script[script_next])
		return 0;
	snprintf(line, sizeof line, "%s", script[script_next++]);
	*buf = line;
	return (int)strlen(line);
}

static void run_script(const char *const *lines)
{
	script = lines;
	script_next = 0;
	cellConsolePoll();
}

/* ---- the settings ---- */
static int32_t lives = 3;
static float gravity = 9.8f;
static CellConsoleBoolean god_mode = 0;
static char player_name[16] = "Player";
static uint8_t difficulty = 1;   /* numeric-validated: 0..3 */
static int32_t fov = 70;         /* validated: even numbers only */
static double music_volume = 0.5; /* in the "audio" namespace */

static int even_only(CellConsoleVariableTypes type, CellConsoleVariableValueUnion value, void *addr, void *priv)
{
	(void)addr, (void)priv;
	return type == CELL_CONSOLE_VARIABLE_INT32 && value.i32 % 2 == 0;
}

int main(void)
{
	printf("CTLCON2 start\n");
	EXPECT(cellConsoleInit() == CELL_CONSOLE_OK, "Init");
	unsigned int conn = cellConsoleConnectionAdd(NULL, tty_write, tty_read_line, NULL);
	EXPECT(conn == 0, "connection");

	unsigned int game = cellConsoleVariableAddGroup("game");
	unsigned int audio = cellConsoleVariableAddGroupWithNamespace("audio", "audio");
	EXPECT(game == 1 && audio == 2, "group ids");

	CellConsoleVariableValidateNumericParam difficulty_range;
	memset(&difficulty_range, 0, sizeof difficulty_range);
	difficulty_range.m_min.ui8 = 0;
	difficulty_range.m_max.ui8 = 3;

	EXPECT(cellConsoleVariableAddInt32(game, "lives", "Lives left", &lives) == 1, "AddInt32");
	EXPECT(cellConsoleVariableAddFloat(game, "gravity", "Gravity (m/s^2)", &gravity) == 2, "AddFloat");
	EXPECT(cellConsoleVariableAddBool(game, "god_mode", "Invulnerable", &god_mode) == 3, "AddBool");
	EXPECT(cellConsoleVariableAddString(game, "player", "Player name", player_name, sizeof player_name) == 4,
	       "AddString");
	EXPECT(cellConsoleVariableAddValidatedUInt8(game, "difficulty", "0 easy .. 3 hard", &difficulty,
	                                            cellConsoleVariableValidateNumeric, &difficulty_range) == 5,
	       "AddValidatedUInt8");
	EXPECT(cellConsoleVariableAddValidatedInt32(game, "fov", "Field of view (even)", &fov, even_only, NULL) == 6,
	       "AddValidatedInt32");
	EXPECT(cellConsoleVariableAddDouble(audio, "music", "Music volume", &music_volume) == 7, "AddDouble");

	static const char *const changes[] = {
		"print",
		"set lives 5",
		"set gravity 1.62",
		"set god_mode true",
		"set player Moon Walker",
		"set difficulty 2",
		"set fov 90",
		"set audio.music 0.25",
		NULL,
	};
	run_script(changes);
	EXPECT(lives == 5 && gravity == 1.62f && god_mode == 1 && strcmp(player_name, "Moon Walker") == 0 &&
	           difficulty == 2 && fov == 90 && music_volume == 0.25,
	       "set changed every setting");

	static const char *const refused[] = {"set difficulty 7", NULL};
	run_script(refused);
	EXPECT(difficulty == 2 && strcmp(last_output, "Illegal uint8 value\n") == 0, "numeric validator refused 7");
	static const char *const odd[] = {"set fov 91", NULL};
	run_script(odd);
	EXPECT(fov == 90 && strcmp(last_output, "Illegal int32 value\n") == 0, "validator refused an odd fov");
	static const char *const bad[] = {"set lives many", NULL};
	run_script(bad);
	EXPECT(lives == 5 && strcmp(last_output, "Invalid int32 value\n") == 0, "unparsable value refused");
	static const char *const unknown[] = {"set music 1", NULL};
	run_script(unknown);
	EXPECT(strcmp(last_output, "Unknown variable 'music'\n") == 0, "namespaced variable needs its full name");

	static const char *const dump[] = {"_dump_variables", NULL};
	run_script(dump);
	EXPECT(strcmp(last_output, "<VARIABLE_DUMP_END>\n") == 0, "dump ended with its end marker");

	EXPECT(cellConsoleVariableRemoveGroup(audio) == (unsigned int)CELL_CONSOLE_EINVAL, "a group with variables stays");
	EXPECT(cellConsoleVariableRemove(&music_volume) == 6, "Remove returns the remaining count");
	EXPECT(cellConsoleVariableRemoveGroup(audio) == CELL_CONSOLE_OK, "empty group removed");
	void *rest[] = {&lives, &gravity, &god_mode, player_name, &difficulty, &fov};
	for (unsigned i = 0; i < sizeof rest / sizeof rest[0]; ++i)
		cellConsoleVariableRemove(rest[i]);
	EXPECT(cellConsoleVariableRemoveGroup(game) == CELL_CONSOLE_OK, "game group removed");
	EXPECT(cellConsoleConnectionRemove(conn) == CELL_CONSOLE_OK, "ConnectionRemove");

	if (failures == 0)
		printf("CTLCON2_OK\n");
	else
		printf("CTLCON2_FAILED %d\n", failures);
	return failures ? 1 : 0;
}
