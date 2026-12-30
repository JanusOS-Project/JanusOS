# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The receiving end of SiFli's DFU protocol, JBM's and JanusOS's: plain C on PSA Crypto, no RTOS,
# so the tests build it on its own.

janus_add_layer(dfu PRIVATE_DEPS mbedTLS)

if(CONFIG_JANUS_LINK_TEST_KEY)
    string(LENGTH "${CONFIG_JANUS_LINK_TEST_KEY}" key_digits)
    if(NOT key_digits EQUAL 64 OR NOT CONFIG_JANUS_LINK_TEST_KEY MATCHES "^[0-9a-fA-F]+$")
        message(FATAL_ERROR "CONFIG_JANUS_LINK_TEST_KEY is not 64 hexadecimal digits")
    endif()
    message(NOTICE "CONFIG_JANUS_LINK_TEST_KEY: whoever knows the key can write this firmware")
endif()
