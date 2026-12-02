/* SPDX-License-Identifier: LGPL-2.1-or-later */

#include <sys/socket.h>

#include "fd-util.h"
#include "fdset.h"
#include "fileio.h"
#include "manager.h"
#include "rm-rf.h"
#include "serialize.h"
#include "service.h"
#include "strv.h"
#include "tests.h"
#include "unit-serialize.h"

static char *runtime_dir = NULL;

STATIC_DESTRUCTOR_REGISTER(runtime_dir, rm_rf_physical_and_freep);

#define EXEC_START_ABSOLUTE \
        "ExecStart 0 /bin/sh \"sh\" \"-e\" \"-x\" \"-c\" \"systemctl --state=failed --no-legend --no-pager >/failed ; systemctl daemon-reload ; echo OK >/testok\""
#define EXEC_START_RELATIVE \
        "ExecStart 0 sh \"sh\" \"-e\" \"-x\" \"-c\" \"systemctl --state=failed --no-legend --no-pager >/failed ; systemctl daemon-reload ; echo OK >/testok\""

static void test_deserialize_exec_command_one(Manager *m, const char *key, const char *line, int expected) {
        _cleanup_(unit_freep) Unit *u = NULL;
        int r;

        ASSERT_OK(unit_new_for_name(m, sizeof(Service), "test.service", &u));

        r = service_deserialize_exec_command(u, key, line);
        log_debug("[%s] → %d (expected: %d)", line, r, expected);
        ASSERT_EQ(r, expected);

        /* Note that the command doesn't match any command in the empty list of commands in 's', so it is
         * always rejected with "Current command vanished from the unit file", and we don't leak anything. */
}

TEST(deserialize_exec_command) {
        _cleanup_(manager_freep) Manager *m = NULL;
        int r;

        r = manager_new(RUNTIME_SCOPE_USER, MANAGER_TEST_RUN_MINIMAL, &m);
        if (manager_errno_skip_test(r))
                return (void) log_notice_errno(r, "Skipping test: manager_new: %m");

        ASSERT_OK(r);

        test_deserialize_exec_command_one(m, "main-command", EXEC_START_ABSOLUTE, /* expected= */ 0);
        test_deserialize_exec_command_one(m, "main-command", EXEC_START_RELATIVE, /* expected= */ 0);
        test_deserialize_exec_command_one(m, "control-command", EXEC_START_ABSOLUTE, /* expected= */ 0);
        test_deserialize_exec_command_one(m, "control-command", EXEC_START_RELATIVE, /* expected= */ 0);

        test_deserialize_exec_command_one(m, "control-command", "ExecStart 0 /bin/sh \"sh\"", /* expected= */ 0);
        test_deserialize_exec_command_one(m, "control-command", "ExecStart 0 /no/command ", -EINVAL);
        test_deserialize_exec_command_one(m, "control-command", "ExecStart 0 /bad/quote \"", -EINVAL);
        test_deserialize_exec_command_one(m, "control-command", "ExecStart s /bad/id x y z", -EINVAL);
        test_deserialize_exec_command_one(m, "control-command", "ExecStart 11", -EINVAL);
        test_deserialize_exec_command_one(m, "control-command", "ExecWhat 11 /a/b c d e", -EINVAL);
}

TEST(timeout_extension) {
        _cleanup_(manager_freep) Manager *m = NULL;
        _cleanup_(unit_freep) Unit *u = NULL;
        _cleanup_fdset_free_ FDSet *fds = NULL;
        usec_t deadline;

        ASSERT_OK(manager_new(RUNTIME_SCOPE_USER, MANAGER_TEST_RUN_MINIMAL | MANAGER_TEST_DONT_OPEN_EXECUTOR, &m));
        _cleanup_(manager_reloading_stopp) _unused_ Manager *reloading = manager_reloading_start(m);
        ASSERT_NOT_NULL(fds = fdset_new());
        ASSERT_OK(unit_new_for_name(m, sizeof(Service), "test.service", &u));
        dual_timestamp_now(&u->state_change_timestamp);
        SERVICE(u)->deserialized_state = SERVICE_START;
        SERVICE(u)->timeout_start_usec = USEC_PER_SEC;
        ASSERT_OK(unit_coldplug(u));
        ASSERT_OK(sd_event_source_get_time(SERVICE(u)->timer_event_source, &deadline));

        /* First restore an unextended timeout, then restore the same extension twice. */
        for (unsigned i = 0; i < 3; i++) {
                _cleanup_fclose_ FILE *f = NULL;
                usec_t restored;

                if (i == 1) {
                        usec_t original = deadline;
                        SERVICE(u)->notify_access = NOTIFY_ALL;
                        service_vtable.notify_message(u, &PIDREF_MAKE_FROM_PID(getpid()), &(struct ucred) {},
                                                      STRV_MAKE("EXTEND_TIMEOUT_USEC=5000000"), fds);
                        ASSERT_OK(sd_event_source_get_time(SERVICE(u)->timer_event_source, &deadline));
                        ASSERT_GT(deadline, original);
                }

                ASSERT_OK(open_serialization_file("test-timeout", &f));
                ASSERT_OK(unit_serialize_state(u, f, fds, /* switching_root= */ false));
                ASSERT_OK(finish_serialization_file(f));
                ASSERT_GT(read_line(f, LONG_LINE_MAX, /* ret= */ NULL), 0); /* Unit name */
                u = unit_free(u);

                ASSERT_OK(unit_new_for_name(m, sizeof(Service), "test.service", &u));
                SERVICE(u)->timeout_start_usec = USEC_PER_SEC;
                ASSERT_OK(unit_deserialize_state(u, f, fds));
                ASSERT_OK(unit_coldplug(u));
                ASSERT_OK(sd_event_source_get_time(SERVICE(u)->timer_event_source, &restored));
                ASSERT_EQ(restored, deadline);
        }
}

static int intro(void) {
        if (enter_cgroup_subroot(/* ret_cgroup= */ NULL) == -ENOMEDIUM)
                return log_tests_skipped("cgroupfs not available");

        ASSERT_NOT_NULL(runtime_dir = setup_fake_runtime_dir());
        return EXIT_SUCCESS;
}

DEFINE_TEST_MAIN_WITH_INTRO(LOG_DEBUG, intro);
