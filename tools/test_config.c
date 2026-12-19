/* Run from the source root with
 * cc -Wall -Wextra tools/test_config.c -o /tmp/hb-test-config && /tmp/hb-test-config
 * Uses only a private temporary INI, no game or SDL. */
#include "../src/linux/config_linux.c"
#include <assert.h>

int main(void) {
    char file[] = "/tmp/hb-settings-XXXXXX";
    int fd = mkstemp(file);
    assert(fd >= 0);
    FILE *f = fdopen(fd, "w");
    assert(f);
    fputs("; comment\r\n[display]\r\nresolution=800x600\r\nvsync=0\r\n"
          "[hellbender]\r\nmouse=0\r\npad=0\r\n[custom]\r\nkeep=yes", f);
    assert(!fclose(f));
    hb_config_set_path(file);
    hb_config_t cfg;
    hb_config_defaults(&cfg);
    assert(hb_config_load(&cfg));
    assert(cfg.width == 800 && cfg.height == 600 && !cfg.pad_enabled);
    cfg.pad_enabled = cfg.fullscreen = 1;
    assert(hb_config_save(&cfg));
    for (int i = 0; i < 2; i++) {
        hb_config_defaults(&cfg);
        assert(hb_config_load(&cfg));
        assert(cfg.fullscreen && cfg.pad_enabled && cfg.width == 800 && cfg.height == 600);
        assert(hb_config_save(&cfg));
    }
    char text[1024] = {0};
    f = fopen(file, "r");
    assert(f && fread(text, 1, sizeof text - 1, f) > 0 && feof(f));
    assert(!fclose(f));
    assert(strstr(text, "; comment") && strstr(text, "vsync=0"));
    assert(strstr(text, "[hellbender]\r\nmouse=0\r\npad=0"));
    assert(strstr(text, "[custom]\r\nkeep=yes"));
    const char *pad = strstr(text, "[pad]");
    assert(pad && !strstr(pad + 1, "[pad]"));
    assert(!unlink(file));
    return 0;
}
