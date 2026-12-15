// Links libduckdb_static.a, registers the compiled-in extensions and uses each
// one, with autoloading and autoinstall impossible: if anything were missing
// from the archive, this would fail rather than download it.
//
// Usage: smoke v<duckdb version> <extension>=<version>...

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duckdb.h"
#include "duckdb_static_extension.h"

int32_t duckdb_register_static_extensions(void);

static duckdb_connection con;

static void fail(const char *what, const char *detail) {
	fprintf(stderr, "FAIL %s: %s\n", what, detail ? detail : "");
	exit(1);
}

static void run(const char *sql) {
	duckdb_result r;
	if (duckdb_query(con, sql, &r) == DuckDBError) {
		fail(sql, duckdb_result_error(&r));
	}
	duckdb_destroy_result(&r);
}

// The query must fail with an error containing `want`.
static void refused(const char *sql, const char *want) {
	duckdb_result r;
	if (duckdb_query(con, sql, &r) != DuckDBError) {
		fail(sql, "succeeded, should have been refused");
	}
	if (!strstr(duckdb_result_error(&r), want)) {
		fail(sql, duckdb_result_error(&r));
	}
	printf("ok   %-60.60s refused\n", sql);
	duckdb_destroy_result(&r);
}

// The first column of the first row, as text; the caller frees it.
static char *scalar(const char *sql) {
	duckdb_result r;
	if (duckdb_query(con, sql, &r) == DuckDBError) {
		fail(sql, duckdb_result_error(&r));
	}
	if (duckdb_row_count(&r) < 1) {
		fail(sql, "no rows");
	}
	char *value = duckdb_value_varchar(&r, 0, 0);
	duckdb_destroy_result(&r);
	if (!value) {
		fail(sql, "NULL");
	}
	return value;
}

static void expect(const char *sql, const char *want) {
	char *got = scalar(sql);
	if (strcmp(got, want) != 0) {
		fprintf(stderr, "FAIL %s: got %s, want %s\n", sql, got, want);
		exit(1);
	}
	printf("ok   %-60.60s = %s\n", sql, got);
	duckdb_free(got);
}

// Whether `name` is one of the <extension>=<version> arguments.
static int linked(int argc, char **argv, const char *name) {
	size_t n = strlen(name);
	for (int i = 2; i < argc; i++) {
		if (strncmp(argv[i], name, n) == 0 && argv[i][n] == '=') {
			return 1;
		}
	}
	return 0;
}

// gatekeeper (a community extension, linked on request): allow one table,
// then enforce on a fresh connection.
static void gatekeeper(duckdb_database db) {
	run("CREATE TABLE secrets AS SELECT 'x' AS token");
	run("CALL gatekeeper_configure(allowed_tables := [{schema_path: ['main'], 'table': 't'}])");
	expect("SELECT code FROM gatekeeper_validate('SELECT * FROM secrets')", "forbidden");
	duckdb_disconnect(&con);
	if (duckdb_connect(db, &con) == DuckDBError) {
		fail("connect", "second connection");
	}
	run("CREATE TABLE t AS SELECT range AS v FROM range(4)");
	run("CALL gatekeeper_enforce()");
	expect("WITH w AS (SELECT v FROM t) SELECT string_agg(v::VARCHAR, ',' ORDER BY v) FROM w", "0,1,2,3");
	refused("SELECT * FROM secrets", "Permission Error");
	refused("SELECT getenv('HOME')", "Permission Error");
}

// quackie_stack (a community extension, linked on request): read a pi session
// of one user message.
static void quackie_stack(void) {
	run("COPY (SELECT * FROM (VALUES "
	    "('{\"type\":\"session\",\"id\":\"s1\",\"timestamp\":\"2026-01-01T00:00:00Z\",\"cwd\":\"/\"}'), "
	    "('{\"type\":\"message\",\"id\":\"m1\",\"timestamp\":\"2026-01-01T00:00:01Z\","
	    "\"message\":{\"role\":\"user\",\"content\":\"hi\"}}'))) "
	    "TO 'smoke-pi.jsonl' (FORMAT csv, HEADER false, QUOTE '', ESCAPE '', DELIMITER '\x01')");
	expect("SELECT string_agg(actor || ':' || kind || ':' || content, ',' ORDER BY seq) "
	       "FROM read_session_events('smoke-pi.jsonl')",
	       "user:message:hi");
}

// textplot (a community extension, linked on request, patched to charts only):
// draw a bar; the QR code function and its dependency are dropped.
static void textplot(void) {
	expect("SELECT tp_bar(5, min := 0, max := 10, width := 4)", "\xF0\x9F\x9F\xA5\xF0\x9F\x9F\xA5\xE2\xAC\x9C\xE2\xAC\x9C");
	refused("SELECT tp_qr('x')", "tp_qr");
}

// The host extensions (community, linked on request): each reads this machine,
// and parses a fixture the same way on every platform. launchd only parses: the
// build sandbox may not run launchctl.
static void host(int argc, char **argv) {
	if (linked(argc, argv, "cpustat")) {
		expect("SELECT count(*) > 0 FROM cpu_times() WHERE mode = 'idle'", "true");
		expect("SELECT seconds FROM cpu_times_from_proc_stat('cpu0 1 2 3 400') WHERE mode = 'idle'", "4.0");
	} else {
		refused("SELECT * FROM cpu_times()", "cpu_times");
	}
	if (linked(argc, argv, "loadavg")) {
		expect("SELECT load_1m >= 0 FROM load_average()", "true");
	}
	if (linked(argc, argv, "memstat")) {
		expect("SELECT total > 0 FROM memory()", "true");
		expect("SELECT used FROM swap_from_meminfo('SwapTotal: 4 kB\nSwapFree: 1 kB')", "3072");
	}
	if (linked(argc, argv, "fsstat")) {
		expect("SELECT count(*) > 0 FROM filesystems()", "true");
		expect("SELECT mount_point FROM filesystems_from_mounts('/dev/sda1 /mnt/a\\040b ext4 rw 0 0')", "/mnt/a b");
	}
	if (linked(argc, argv, "netif")) {
		expect("SELECT count(*) > 0 FROM network_interfaces()", "true");
		expect("SELECT tx_bytes FROM network_interfaces_from_proc_net_dev('lo: 1 2 3 4 5 6 7 8 9 10 11 12')", "9");
	}
	if (linked(argc, argv, "procstat")) {
		expect("SELECT uptime > 0 FROM boot_time()", "true");
		expect("SELECT sum(count) > 0 FROM process_states()", "true");
		expect("SELECT state FROM process_states_from_stat('42 (a (b) c) T 1')", "stopped");
	}
	if (linked(argc, argv, "launchd")) {
		expect("SELECT label || ':' || pid FROM launchd_jobs_from_text("
		       "'gui/501 = {\n\tservices = {\n\t\t     123      - \tcom.example.job\n\t}\n}\n')",
		       "com.example.job:123");
	}
}

int main(int argc, char **argv) {
	if (argc < 2) {
		fail("usage", "smoke v<version> <extension>=<version>...");
	}
	if (duckdb_register_static_extensions() != 0) {
		fail("duckdb_register_static_extensions", "an extension did not register");
	}
	duckdb_database db;
	if (duckdb_open(NULL, &db) == DuckDBError || duckdb_connect(db, &con) == DuckDBError) {
		fail("open", "in-memory database");
	}

	expect("SELECT version()", argv[1]);

	// Every extension: loadable, statically linked, at the pinned version.
	char sql[512];
	for (int i = 2; i < argc; i++) {
		char name[128];
		const char *eq = strchr(argv[i], '=');
		if (!eq || (size_t)(eq - argv[i]) >= sizeof(name)) {
			fail("argument", argv[i]);
		}
		memcpy(name, argv[i], eq - argv[i]);
		name[eq - argv[i]] = 0;
		snprintf(sql, sizeof(sql), "LOAD %s", name);
		run(sql);
		snprintf(sql, sizeof(sql),
		         "SELECT install_mode || ' ' || extension_version FROM duckdb_extensions() "
		         "WHERE extension_name = '%s' AND loaded",
		         name);
		char want[160];
		snprintf(want, sizeof(want), "STATICALLY_LINKED %s", eq + 1);
		expect(sql, want);
	}

	// And use them.
	expect("SELECT ('{\"a\": 42}'::JSON)->>'a'", "42");                                    // json
	expect("SELECT strftime(TIMESTAMPTZ '2024-01-01 00:00:00+00' AT TIME ZONE 'Asia/Tokyo', '%H')", "09"); // icu
	run("COPY (SELECT range AS v FROM range(1000)) TO 'smoke.parquet' (FORMAT parquet)"); // parquet
	expect("SELECT sum(v) FROM read_parquet('smoke.parquet')", "499500");
	run("ATTACH 'ducklake:smoke.ducklake' AS lake (DATA_PATH 'smoke-data/')");           // ducklake
	run("CREATE TABLE lake.t AS SELECT range AS v FROM range(10)");
	expect("SELECT sum(v) FROM lake.t", "45");
	run("ATTACH 'ducklake:sqlite:smoke-catalog.sqlite' AS sqlake (DATA_PATH 'smoke-sqlite-data/')"); // sqlite_scanner
	run("CREATE TABLE sqlake.t AS SELECT range AS v FROM range(10)");
	expect("SELECT sum(v) FROM sqlake.t", "45");
	expect("SELECT count(*) > 0 FROM duckdb_functions() WHERE function_name LIKE 'postgres%'", "true");   // postgres
	expect("SELECT count(*) > 0 FROM duckdb_secret_types() WHERE type = 's3'", "true");              // httpfs
	expect("SELECT count(*) > 0 FROM duckdb_functions() WHERE function_name LIKE 'quack%'", "true");     // quack

	if (linked(argc, argv, "quackie_stack")) {
		quackie_stack();
	} else {
		refused("SELECT * FROM read_session_events('x')", "read_session_events");
	}
	if (linked(argc, argv, "textplot")) {
		textplot();
	} else {
		refused("SELECT tp_bar(1)", "tp_bar");
	}
	host(argc, argv);
	// Last: it enforces a policy on the connection that refuses the checks above.
	if (linked(argc, argv, "gatekeeper")) {
		gatekeeper(db);
	} else {
		refused("SELECT * FROM gatekeeper_validate('SELECT 1')", "gatekeeper_validate");
	}

	duckdb_disconnect(&con);
	duckdb_close(&db);
	printf("all good\n");
	return 0;
}
