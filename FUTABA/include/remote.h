// remote.h — call game methods through a remote thread.
#pragma once
#include "futaba.h"

namespace Remote {
    bool CallPickItem(u64 moduleBase, u64 itemModule, u32 runtimeId,
                      u64 methodOffset);
}
