#include "updater.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    char tag[40], name[160];
    assert(upd_newer("v0.12.0", "0.11.4") && upd_newer("1.0", "0.99.9") && upd_newer("v0.11.10", "0.11.9"));
    assert(!upd_newer("0.11.4", "0.11.4") && !upd_newer("0.11.3", "0.11.4"));
    assert(!upd_newer("latest", "0.1") && !upd_newer("0.2", "0.0.0-dev") && !upd_newer("0.2-rc1", "0.1"));
    assert(upd_tag_from_url("https://github.com/quatric/X/releases/tag/v0.5.5", tag, sizeof tag) &&
           !strcmp(tag, "v0.5.5"));
    assert(!upd_tag_from_url("https://github.com/quatric/X/releases", tag, sizeof tag));
    assert(!upd_tag_from_url("https://github.com/quatric/X/releases/tag/v1;rm", tag, sizeof tag));
    assert(upd_asset_name("X", name, sizeof name) && strstr(name, "X-") == name);
    puts("updater ok");
    return 0;
}
