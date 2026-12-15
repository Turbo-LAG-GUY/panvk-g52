// List DRM devices the way Mesa's Vulkan runtime sees them (drmGetDevices2), without opening any node.
#include <stdio.h>
#include <xf86drm.h>
int main(void)
{
    drmDevicePtr d[16];
    int n = drmGetDevices2(0, d, 16);
    for (int i = 0; i < n; i++) {
        printf("device %d bustype %d render %s primary %s\n", i, d[i]->bustype,
               (d[i]->available_nodes & (1 << DRM_NODE_RENDER)) ? d[i]->nodes[DRM_NODE_RENDER] : "-",
               (d[i]->available_nodes & (1 << DRM_NODE_PRIMARY)) ? d[i]->nodes[DRM_NODE_PRIMARY] : "-");
        if (d[i]->bustype == DRM_BUS_PLATFORM) {
            printf("  fullname %s\n", d[i]->businfo.platform->fullname);
            for (char **c = d[i]->deviceinfo.platform->compatible; c && *c; c++)
                printf("  compatible %s\n", *c);
        }
    }
    drmFreeDevices(d, n);
    return 0;
}
