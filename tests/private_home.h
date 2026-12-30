/* A home of its own for a test program. Commands such as `toggle syntax` save
 * the setting, and a test must not change the settings of whoever runs it. */
#ifndef TAM_EDIT_PRIVATE_HOME_H
#define TAM_EDIT_PRIVATE_HOME_H

#include <stdio.h>
#include <stdlib.h>
#include <tam.h>

static char private_home_dir[] = "/tmp/tam-edit-test-XXXXXX";

static void private_home_remove(void)
{
    const char *const argv[] = {"rm", "-rf", "--", private_home_dir, NULL};
    tam_exec_result_t res = tam_exec(argv, 5000);
    tam_exec_result_free(&res);
}

static void private_home(void)
{
    static const char *const unset[] = {
        "TAM_EDIT_CONFIG_HOME", "TAMLINUX_ACTIONS_FILE", "TAM_UI",
        "WAYLAND_DISPLAY", "DISPLAY"};
    if (mkdtemp(private_home_dir) == NULL) {
        perror("mkdtemp");
        exit(2);
    }
    setenv("HOME", private_home_dir, 1);
    setenv("XDG_CONFIG_HOME", private_home_dir, 1);
    setenv("XDG_STATE_HOME", private_home_dir, 1);
    for (size_t i = 0; i < sizeof(unset) / sizeof(unset[0]); i++) unsetenv(unset[i]);
    atexit(private_home_remove);
}

#endif
