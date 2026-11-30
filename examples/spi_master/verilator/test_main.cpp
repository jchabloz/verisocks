/*
Note: this file has been generated from the template templates/test_main.cpp.mako

Copyright (c) 2025-2026 Jérémie Chabloz

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/

#include "verilated.h"
#include "vsl.h"
#include "Vspi_master_tb.h"
#include "Vspi_master_tb__Syms.h"

#include <cstdlib>
#include <cstdio>
#include <memory>

#include <argp.h>

// Argp configuration
static const struct argp_option argp_options[] = {
    {"port",    'p', "PORT",    0, "Use socket port number PORT (default: 5100)"},
    {"timeout", 't', "TIMEOUT", 0, "Use socket TIMEOUT (seconds) (default: 5s)"},
    {0}
};

// Arguments structure
typedef struct arguments {
    int port_number;
    int timeout;
} arguments_t;

// Arguments parsing function
static error_t argp_parse_opt (int key, char* arg, struct argp_state* state) {
    arguments_t* arguments = (arguments_t*) (state->input);
    switch (key) {
        case 'p':
            arguments->port_number = std::atoi(arg);
            if (0 > arguments->port_number) {
                argp_error(state, "Invalid argument for PORT\n");
            }
            break;
        case 't':
            arguments->timeout = std::atoi(arg);
            if (0 >= arguments->timeout) {
                argp_error(state, "Invalid argument for TIMEOUT\n");
            }
            break;
        default:
            return ARGP_ERR_UNKNOWN;
    }
    return 0;
}

static const struct argp argp = {argp_options, argp_parse_opt, 0, 0};

// Optional hook function
// Uncomment and edit according to your needs
//void hook (const int code, vsl::VslInteg<Vspi_master_tb>* p_vx) {}

//======================

int main(int argc, char** argv, char**) {

    // Initialize arguments with default values
    arguments_t arguments {5100, 5};

    // Parse arguments
    if (0 != argp_parse(&argp, argc, argv, 0, 0, &arguments)) {
        return -1;
    }

    // Setup context, defaults, and parse command line
    Verilated::debug(0);
    const std::unique_ptr<VerilatedContext> contextp{new VerilatedContext};
    contextp->commandArgs(argc, argv);

    // Construct the Verilated model, from Vtop.h generated from Verilating
    const std::unique_ptr<Vspi_master_tb> topp {new Vspi_master_tb{contextp.get()}};

    // Setup traceing
    #ifdef DUMP_FILE
    Verilated::traceEverOn(true);
    #endif

    // Dump public variables
    contextp->internalsDump();

    // Create top VSL instance
    vsl::VslInteg<Vspi_master_tb> vslx{
        topp.get(), arguments.port_number, arguments.timeout};

    // Optional hook function - Uncomment to use
    //vslx.set_hook(hook);

    // Register public variables
    // Scalar variables
    vslx.register_scalar("transaction_counter",
        &topp->spi_master_tb->i_spi_master->transaction_counter,
        VLVT_UINT32, 32u);
    // Array variables
    vslx.register_array("rx_buffer",
        topp->spi_master_tb->i_spi_master->rx_buffer.m_storage,
        VLVT_UINT8, 8u, 8u);
    vslx.register_array("tx_buffer",
        topp->spi_master_tb->i_spi_master->tx_buffer.m_storage,
        VLVT_UINT8, 8u, 7u);
    // Named events
    #if VERILATOR_VERSION_INTEGER >= 5054000
    // Temporary (?) workaround for named events with Verilator >= 5.054
    vslx.register_event("start_transaction",
        &topp->spi_master_tb->i_spi_master->__Vnontrivs.start_transaction);
    vslx.register_event("end_transaction",
        &topp->spi_master_tb->i_spi_master->__Vnontrivs.end_transaction);
    #else
    vslx.register_event("start_transaction",
        &topp->spi_master_tb->i_spi_master->start_transaction);
    vslx.register_event("end_transaction",
        &topp->spi_master_tb->i_spi_master->end_transaction);
    #endif

    // Run simulation
    int retval = vslx.run();

    return retval;
}
