// SPDX-License-Identifier: GPL-3.0-only
#include "uhci.hpp"
namespace {
hbboot::usb::Status status __attribute__((section(".data")))={};
}
extern "C" unsigned usb_start_wrapper(){
    atv_boot_info info{};
    hbboot::usb::start(info,0,status);
    return (status.keyboards?1u:0u)|(status.receivers?2u:0u);
}
extern "C" unsigned usb_poll_wrapper(){
    hbboot::Key key{};
    return hbboot::usb::poll(key,status)?unsigned(key):0;
}
