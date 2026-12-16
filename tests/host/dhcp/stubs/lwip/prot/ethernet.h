#pragma once
#include "lwip/arch.h"
#define ETH_HWADDR_LEN 6
struct eth_addr {
  u8_t addr[ETH_HWADDR_LEN];
};
