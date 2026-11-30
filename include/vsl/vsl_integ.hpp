/***************************************************************************//**
 @file vsl_integ.hpp
 @brief Verisocks integration header for Verilator-based simulation control.

 This header defines the `vsl::VslInteg` template class, which provides a
 top-level interface for integrating Verisocks with a Verilated model. It
 implements a finite-state machine (FSM) to manage socket communication,
 command processing, and simulation control.

 Features:
 - Socket server setup and client connection management.
 - Command and sub-command handler registration and dispatch.
 - Registration and access of Verilated variables (scalars, arrays,
   parameters, events).
 - Callback management for simulation time and value changes.
 - Main FSM for simulation lifecycle: initialization, connection, command
   processing, simulation running, and graceful shutdown.

 Usage:
 - Instantiate `VslInteg<T>` with your Verilated model type.
 - Register variables and events to expose them to Verisocks commands.
 - Call `run()` to start the FSM and handle remote commands.

 @author Jérémie Chabloz
 @copyright Copyright (c) 2024-2026 Jérémie Chabloz Distributed under the MIT
 License. See file for details.
*******************************************************************************/
/*
MIT License

Copyright (c) 2024-2026 Jérémie Chabloz

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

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

#ifndef VSL_INTEG_HPP
#define VSL_INTEG_HPP

#include "cJSON.h"
#include "version.h"
#include "vs_server.h"
#include "vs_logging.h"
#include "vs_msg.h"
#include "verilated.h"
#include "verilated_syms.h"
#include "vsl/vsl_types.hpp"
#include "vsl/vsl_clocks.hpp"
#include "vsl/vsl_macros.hpp"
// #include "vsl/vsl_dump.hpp"

#include <cstdio>
#include <functional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <memory>

#undef __MOD__
#define __MOD__ "vsl"

/* Events codes definition - To be used in hook function */
#define VSL_EVT_PRE_EVAL  0
#define VSL_EVT_POST_EVAL 1

/**
 * @brief Helper macro to declare a command handler function prototype
 *
 * As part of all command handler function prototypes, a `vsl::VslInteg` object
 * is passed by reference.
 *
 * @param cmd Command short name
 */
#define VSL_CMD_HANDLER(cmd) VSL_ ## cmd ## _cmd_handler(VslInteg& vx)

/**
 * @brief Helper macro that is replaced by a command handler function name
 * @param cmd Command short name
 */
#define VSL_CMD_HANDLER_NAME(cmd) VSL_ ## cmd ## _cmd_handler

namespace vsl{

/**
 * @enum VslState
 * @brief Internal state values for the VSL finite-state machine
 */
enum VslState {
    VSL_STATE_INIT,        ///<Initial state, Verisocks server socket not initialized
    VSL_STATE_CONNECT,     ///<Socket created, bound to address, waiting for connection
    VSL_STATE_WAITING,     ///<Connected and waiting to receive next command
    VSL_STATE_PROCESSING,  ///<Processing a command
    VSL_STATE_SIM_RUNNING, ///<Simulation running
    VSL_STATE_SIM_FINISH,  ///<Finish simulation
    VSL_STATE_EXIT,        ///<Exiting Verisocks
    VSL_STATE_ERROR        ///<Error state (e.g. timed out while waiting for a connection)
};

/**
 * @class VslInteg
 * @brief Top-level class to use for using Verisocks with Verilator
 *
 * This class is a template which takes as parameter the verilated model class.
 *
 * @tparam T Model class
 */
template<typename T>
class VslInteg {

public:

    /**
     * @brief Construct a new VslInteg object
     *
     * @param p_model Pointer to the Verilated model instance.
     * @param port The port number to be used. Default is 5100.
     * @param timeout The timeout duration in seconds. Default is 120.
     */
    VslInteg(T* p_model, const int port=5100, const int timeout=120);
    ~VslInteg();

    /**
     * @brief Returns a pointer to the registered model instance
     */
    inline const T* model() {return p_model;}

    /**
     * @brief Returns a pointer to the registered Verilator context
     */
    inline const VerilatedContext* context() {return p_context;}

    /**
     * @brief Run Verisocks FSM
     *
     * This is the main function to be used from the top-level C++ testbench
     * code. It will launch the Verisocks finite-state machine and will expect
     * a client to connect to the exposed socket. Once connected, it will be
     * expecting to receive Verisocks commands to control the Verilated
     * testbench simulation.
     */
    int run();

    /* Hooks */
    using Hook = void(*)(const int code, VslInteg<T>* p_vx);

    /**
     * @brief Register hook function
     * 
     * @param hook Hook function pointer
     */
    void set_hook(Hook hook) {
        this->hook = hook;
    };

    /**
     * @brief Register a clock variable
     *
     * The clock is also registered as a scalar 1-bit wide variable within the
     * variable map and can thus be accessed as a variable as well.
     *
     * @param name Name of the clock
     * @param datap Pointer to the corresponding Verilator variable
     * @param period Period of the clock
     * @param unit Time unit used for the clock period parameter
     * @param duty_cycle Clock duty cycle
     * @param enable Enable the clock
     * @return 0 if successful, -1 if the clock could not be registered
     * (invalid period, time unit or duty cycle)
     */
    inline int register_clock(const char* name, std::any datap,
        const double period, const char* unit, const double duty_cycle,
        const bool enable = false) {
            if (0 > clock_map.add_clock(
                name, datap, period, unit, duty_cycle, p_context, enable
            )) {return -1;}
            register_variable(name, datap, VLVT_UINT8, VSL_TYPE_SCALAR, 1u);
            return 0;
    }

    /**
     * @brief Register a scalar variable
     *
     * This function shall be used from the top-level C++ testbench code in
     * order to register a scalar variable to be accessible with Verisocks
     * commands.
     *
     * @param namep Name of the variable as registered by Verisocks and how it
     * will be used within Verisocks commands
     * @param datap Pointer to the variable in the verilated C++ code
     * @param vltype Variable verilated type
     * @param width Variable width (should be consistent with vltype)
     */
    inline void register_scalar(const char* namep, std::any datap,
        VerilatedVarType vltype, size_t width) {
            register_variable(namep, datap, vltype, VSL_TYPE_SCALAR, width);
    }

    /**
     * @brief Register a parameter variable
     *
     * This function shall be used from the top-level C++ testbench code in
     * order to register a parameter variable to be accessible with Verisocks
     * commands.
     *
     * @param namep Name of the parameter variable as registered by Verisocks
     * and how it will be used within Verisocks commands
     * @param datap Pointer to the parameter variable in the verilated C++ code
     * @param vltype Variable verilated type
     * @param width Variable width (should be consistent with vltype)
     */
    inline void register_param(const char* namep, std::any datap,
        VerilatedVarType vltype, size_t width) {
            register_variable(namep, datap, vltype, VSL_TYPE_PARAM, width);
    }

    /**
     * @brief Register an array variable
     *
     * This function shall be used from the top-level C++ testbench code in
     * order to register an array variable to be accessible with Verisocks
     * commands.
     *
     * @param namep Name of the array variable as registered by Verisocks and
     * how it will be used within Verisocks commands
     * @param datap Pointer to the array variable in the verilated C++ code
     * @param vltype Variable verilated type
     * @param width Variable width (should be consistent with vltype)
     * @param depth Array depth
     */
    inline void register_array(const char* namep, std::any datap,
        VerilatedVarType vltype, size_t width, size_t depth) {
            register_variable(
                namep, datap, vltype, VSL_TYPE_ARRAY, width, depth);
    }

    /**
     * @brief Register an event variable
     *
     * This function shall be used from the top-level C++ testbench code in
     * order to register an event variable to be accessible with Verisocks
     * commands.
     *
     * @param namep Name of the event variable as registered by Verisocks and
     * how it will be used within Verisocks commands
     * @param eventp Pointer to the event variable in the verilated C++ code
     */
    inline void register_event(const char* namep, VlEvent* eventp) {
        register_variable(namep, eventp, VLVT_UINT8, VSL_TYPE_EVENT, 1u);
    }

    /**
     * @brief Sets the user sim information
     * 
     * The user sim info text is returned with the get(sim_info) Verisocks
     * command in the user_info field. It can be an arbitrary text.
     * 
     * @param txt User information text
     */
    void set_user_sim_info(const char* txt) {
        sim_user_info = std::string {txt};
    }

private:
    VslState _state {VSL_STATE_INIT}; //Verisocks state
    cJSON* p_cmd {nullptr}; //Pointer to current/latest command

    /* Command handler functions map */
    std::unordered_map<std::string, std::function<void(VslInteg&)>>
    cmd_handlers_map {};

    /* Sub-command handler functions map */
    std::unordered_map<std::string, std::function<void(VslInteg&)>>
    sub_cmd_handlers_map {};

    VslVarMap var_map {};          //Map of Verilator variables
    VslClockMap clock_map {};      //Map of clock variables

    T* p_model;                    //Pointer to verilated model instance
    VerilatedContext* p_context;   //Pointer to Verilator context
    int num_port {5100};           //Port number
    int num_timeout_sec {120};     //Timeout, in seconds
    int fd_server_socket {-1};     //File descriptor, server socket
    int fd_client_socket {-1};     //File descriptor, connected client socket
    bool _is_connected {false};    //Socket connection status
    vs_uuid_t uuid {0u, VS_UUID_NULL};  //Transaction UUID
    std::string sim_user_info;     //User-provided info provided as sim info

    /* Evaluation hooks */
    Hook hook = nullptr;

    /* Simulation time representation for timestamps*/
    VslTimeDef time_def{0, nullptr, 0, nullptr}; //Sim time definition
    inline const uint64_t sim_time(void) {
        return time_def.repr_factor * p_context->time();
    }
    inline const char* sim_time_unit(void) {
        return time_def.repr_unit;
    }

    //#ifdef DUMP_FST
    //std::unique_ptr<VerilatedFstC> p_trace;
    //#elifdef DUMP_VCD
    //std::unique_ptr<VerilatedVcdC> p_trace;
    //#endif

    /* Callbacks management */
    bool b_has_time_callback {false};
    bool b_has_value_callback {false};
    bool b_has_change_only_callback {false};
    vsl_time_t cb_time {0ull};
    std::string cb_value_path;
    double cb_value {0.0};
    double cb_prev_value {0.0};  // Variable value at previous check

    /* Model evaluation state */
    bool b_eval_required {true};

    /* State machine functions */
    void main_init();
    void main_connect();
    void main_wait();
    void main_process();
    void main_sim();
    void main_sim_finish();

    /* Function to register variables into the Verisocks variable map */
    void register_variable(const char* namep, std::any datap,
        VerilatedVarType vltype, VslType type, size_t dims, size_t width,
        size_t depth) {
            var_map.add_var(namep, datap, vltype, type, dims, width, depth);
    }
    void register_variable(const char* namep, std::any datap,
        VerilatedVarType vltype, VslType type, size_t width, size_t depth) {
            var_map.add_var(namep, datap, vltype, type, 2u, width, depth);
    }
    void register_variable(const char* namep, std::any datap,
        VerilatedVarType vltype, VslType type, size_t width) {
            var_map.add_var(namep, datap, vltype, type, 0, width, 0u);
    }

    /* Callback functions*/
    int register_value_callback(const char* path, const double value);
    int register_time_callback(const vsl_time_t time);
    void clear_callbacks() {
        b_has_time_callback = false;
        b_has_value_callback = false;
        b_has_change_only_callback = false;
    }

    inline const bool has_callback() {
        return (b_has_value_callback || b_has_time_callback);
    }
    inline const bool has_value_callback() {return b_has_value_callback;}
    inline const bool has_time_callback() {return b_has_time_callback;}
    const bool check_value_callback();

    /* Simulation control wrappers functions */
    void eval();
    const bool has_events_pending() const;
    const vsl_time_t next_event_time() const;

    /* Utility functions */
    VslVar* get_registered_variable(std::string str_path) {
        return var_map.get_var(str_path);
    }

    /* Get a pointer for a given public variable */
    VerilatedVar* get_var(std::string str_path);

    /* Declaration of command handlers functions */
    /*
    In order to be able to insert functions in a command handlers function map,
    they need to be declared as static functions! Alternatively, they could
    also be declared as friend functions and then be defined outside of the
    VslInteg class, however using a template class makes it a lot more
    difficult. Note that, since static functions cannot access non-static
    members, we anyway have to pass in parameter a reference of the class
    instance to which it has to apply, thus the benefit of encapsulating the
    handler functions as class members is limited to say the least.
    */
    static void VSL_CMD_HANDLER(info);
    static void VSL_CMD_HANDLER(get);
    static void VSL_CMD_HANDLER(get_sim_info);
    static void VSL_CMD_HANDLER(get_sim_time);
    static void VSL_CMD_HANDLER(get_value);
    static void VSL_CMD_HANDLER(get_variables);
    static void VSL_CMD_HANDLER(get_clocks);
    static void VSL_CMD_HANDLER(finish);
    static void VSL_CMD_HANDLER(stop);
    static void VSL_CMD_HANDLER(exit);
    static void VSL_CMD_HANDLER(run);
    static void VSL_CMD_HANDLER(run_for_time);
    static void VSL_CMD_HANDLER(run_until_time);
    static void VSL_CMD_HANDLER(run_until_change);
    static void VSL_CMD_HANDLER(run_to_next);
    static void VSL_CMD_HANDLER(set);
    static void VSL_CMD_HANDLER(set_value);
    static void VSL_CMD_HANDLER(set_clk_en);
    static void VSL_CMD_HANDLER(set_clk_cfg);
    static void VSL_CMD_HANDLER(not_supported);
};

/******************************************************************************
Constructor
******************************************************************************/
template<typename T>
VslInteg<T>::VslInteg(T* p_model, const int port, const int timeout) {
    vs_log_mod_debug(__MOD__, "Constructor called (%s)", __FILE__);

    /* Check that the type parameter corresponds to a verilated model */
    static_assert(std::is_base_of<VerilatedModel,T>::value,
        "Error, expecting a derived class of VerilatedModel");

    this->p_model = p_model;
    p_context = p_model->contextp();
    num_port = port;
    num_timeout_sec = timeout;
    time_def = get_sim_time_def(p_context);

    //#ifdef DUMP_FST
    //p_trace = std::unique_ptr<VerilatedFstC>{new VerilatedFstC};
    //p_model->trace(p_trace.get(), DUMP_LEVELS);
    //p_trace->open("dump.fst");
    //#elifdef DUMP_VCD
    //p_trace = std::unique_ptr<VerilatedVcdC>{new VerilatedVcdC};
    //p_model->trace(p_trace.get(), DUMP_LEVELS);
    //p_trace->open("dump.vcd");
    //#endif

    // Add commands handler functions to the relevant maps
    cmd_handlers_map["info"]   = VSL_CMD_HANDLER_NAME(info);
    cmd_handlers_map["get"]    = VSL_CMD_HANDLER_NAME(get);
    cmd_handlers_map["set"]    = VSL_CMD_HANDLER_NAME(set);
    cmd_handlers_map["run"]    = VSL_CMD_HANDLER_NAME(run);
    cmd_handlers_map["finish"] = VSL_CMD_HANDLER_NAME(finish);
    cmd_handlers_map["stop"]   = VSL_CMD_HANDLER_NAME(stop);
    cmd_handlers_map["exit"]   = VSL_CMD_HANDLER_NAME(exit);

    // Add sub-commands handler functions to the relevant maps
    sub_cmd_handlers_map["get_sim_info"]     = VSL_CMD_HANDLER_NAME(get_sim_info);
    sub_cmd_handlers_map["get_sim_time"]     = VSL_CMD_HANDLER_NAME(get_sim_time);
    sub_cmd_handlers_map["get_type"]         = VSL_CMD_HANDLER_NAME(not_supported);
    sub_cmd_handlers_map["get_value"]        = VSL_CMD_HANDLER_NAME(get_value);
    sub_cmd_handlers_map["get_variables"]    = VSL_CMD_HANDLER_NAME(get_variables);
    sub_cmd_handlers_map["get_clocks"]       = VSL_CMD_HANDLER_NAME(get_clocks);
    sub_cmd_handlers_map["set_value"]        = VSL_CMD_HANDLER_NAME(set_value);
    sub_cmd_handlers_map["set_clk_en"]       = VSL_CMD_HANDLER_NAME(set_clk_en);
    sub_cmd_handlers_map["set_clk_cfg"]      = VSL_CMD_HANDLER_NAME(set_clk_cfg);
    sub_cmd_handlers_map["run_for_time"]     = VSL_CMD_HANDLER_NAME(run_for_time);
    sub_cmd_handlers_map["run_to_next"]      = VSL_CMD_HANDLER_NAME(run_to_next);
    sub_cmd_handlers_map["run_until_time"]   = VSL_CMD_HANDLER_NAME(run_until_time);
    sub_cmd_handlers_map["run_until_change"] = VSL_CMD_HANDLER_NAME(run_until_change);
    return;
}

/******************************************************************************
Destructor
******************************************************************************/
template<typename T>
VslInteg<T>::~VslInteg() {
    vs_log_mod_debug(__MOD__, "Destructor called (%s)", __FILE__);
    //#ifdef DUMP_FILE
    //if (nullptr != p_trace) p_trace->close();
    //#endif
    if (0 < fd_server_socket) vs_server_close_socket(fd_server_socket);
    if (nullptr != p_cmd) cJSON_Delete(p_cmd);
    return;
}

/******************************************************************************
Finite state-machine
******************************************************************************/
template<typename T>
int VslInteg<T>::run() {
    std::printf("*******************************************\n");
    std::printf("*  __   __       _             _          *\n");
    std::printf("*  \\ \\ / /__ _ _(_)___ ___  __| |__ ___   *\n");
    std::printf("*   \\ V / -_) '_| (_-</ _ \\/ _| / /(_-<   *\n");
    std::printf("*    \\_/\\___|_| |_/__/\\___/\\__|_\\_\\/__/   *\n");
    std::printf("*                                         *\n");
    std::printf("*          Verilator integration          *\n");
    std::printf("* Copyright (c) 2024-2026 Jérémie Chabloz *\n");
    std::printf("*******************************************\n");

    #ifdef VSL_TIMING
    vs_log_mod_info(__MOD__, "Verilated with timing extension");
    #else
    vs_log_mod_info(__MOD__, "Verilated without timing extension");
    #endif
    vs_log_mod_info(__MOD__, "Verisocks version: " VERISOCKS_VERSION);

    while(true) {
        switch (_state) {
        case VSL_STATE_INIT:
            main_init();
            break;
        case VSL_STATE_CONNECT:
            main_connect();
            break;
        case VSL_STATE_WAITING:
            main_wait();
            break;
        case VSL_STATE_PROCESSING:
            main_process();
            if (_state == VSL_STATE_PROCESSING) {
                _state = VSL_STATE_WAITING;
            }
            break;
        case VSL_STATE_SIM_RUNNING:
            main_sim();
            break;
        case VSL_STATE_SIM_FINISH:
            main_sim_finish();
            break;
        case VSL_STATE_EXIT:
            if (0 <= fd_server_socket) {
                vs_server_close_socket(fd_server_socket);
                fd_server_socket = -1;
                _is_connected = false;
            }
            return 0;
        case VSL_STATE_ERROR:
        default:
            vs_log_mod_error(__MOD__,
                "Exiting Verisocks main loop (error state)");
            if (0 <= fd_server_socket) {
                vs_server_close_socket(fd_server_socket);
                fd_server_socket = -1;
                _is_connected = false;
            }
            return 1;
        } //switch (_state)
    }
    return 2;
}

/******************************************************************************
Main finite state-machine - Initialization
******************************************************************************/
template<typename T>
void VslInteg<T>::main_init() {

    /* Check state consistency */
    if (_state != VSL_STATE_INIT) {
        vs_log_mod_error(__MOD__, "Wrong state in init function %d", _state);
        _state = VSL_STATE_ERROR;
        return;
    }

    /* Create server socket */
    fd_server_socket = vs_server_make_socket(num_port);
    if (0 > fd_server_socket) {
        vs_log_mod_error(__MOD__, "Issue making socket at port %d", num_port);
        _state = VSL_STATE_ERROR;
        return;
    }

    /* Get server socket address */
    vs_sock_addr_t socket_address = vs_server_get_address(fd_server_socket);

    /* Logs server address and port number */
    vs_log_mod_info(__MOD__, "Server address: %d.%d.%d.%d",
        (socket_address.address & 0xff000000) >> 24u,
        (socket_address.address & 0x00ff0000) >> 16u,
        (socket_address.address & 0x0000ff00) >> 8u,
        (socket_address.address & 0x000000ff)
    );
    vs_log_mod_info(__MOD__, "Port: %d", socket_address.port);

    /* Update state */
    _state = VSL_STATE_CONNECT;
    return;
}

/******************************************************************************
Main finite state-machine - Waiting for connection
******************************************************************************/
template<typename T>
void VslInteg<T>::main_connect() {
    char hostname_buffer[128];
    struct timeval timeout;
    timeout.tv_sec = num_timeout_sec;
    timeout.tv_usec = 0;

    vs_log_mod_info(
        __MOD__,
        "Waiting for a client to connect (%ds timeout) ...",
        (int) timeout.tv_sec);
    fd_client_socket = vs_server_accept(
        fd_server_socket, hostname_buffer, sizeof(hostname_buffer), &timeout);
    if (0 > fd_client_socket) {
        vs_log_mod_error(__MOD__, "Failed to connect");
        _state = VSL_STATE_ERROR;
        return;
    }
    vs_log_mod_info(__MOD__, "Connected to %s", hostname_buffer);
    _state = VSL_STATE_WAITING;
    return;
}

/******************************************************************************
Main finite state-machine - Waiting for command
******************************************************************************/
template<typename T>
void VslInteg<T>::main_wait() {
    char *read_buffer = nullptr;
    int msg_len;
    vs_msg_info_t msg_info = VS_MSG_INFO_INIT_UNDEF;

    msg_len = vs_msg_read_alloc(
        fd_client_socket, &read_buffer, VS_MSG_MAX_LEN, &msg_info);
    if (0 > msg_len) {
        vs_server_close_socket(fd_client_socket);
        fd_client_socket = -1;
        vs_log_mod_info(
            __MOD__,
            "Lost connection. Waiting for a client to (re-)connect ..."
        );
        _state = VSL_STATE_CONNECT;
        return;
    }
    uuid.valid = msg_info.uuid.valid;
    if (uuid.valid) {
        memcpy(uuid.value, msg_info.uuid.value, VS_UUID_LEN);
    }
    if (nullptr == read_buffer) {
        vs_log_mod_warning(
            __MOD__,
            "Received message longer than maximum length, discarding it"
        );
        VSL_MSG_RETURN_VX("error", "Message too long - Discarding");
        return;
    }
    vs_log_mod_debug(__MOD__, "Message: %s", &read_buffer[2]);
    if (nullptr != p_cmd) {
        cJSON_Delete(p_cmd);
    }
    p_cmd = vs_msg_read_json(read_buffer, &msg_info);
    free(read_buffer);
    if (nullptr != p_cmd) {
        _state = VSL_STATE_PROCESSING;
        return;
    }
    vs_log_mod_warning(
        __MOD__,
        "Received message content cannot be interpreted as a valid JSON \
content. Discarding it."
    );
    VSL_MSG_RETURN_VX("error", "Invalid message content - Discarding");
    return;
}

/******************************************************************************
Main finite state-machine - Process command
******************************************************************************/
template<typename T>
void VslInteg<T>::main_process() {
    char *c_str_cmd;
    std::string str_cmd;
    cJSON *p_item_cmd;

    /* Get the command field from the JSON message content */
    p_item_cmd = cJSON_GetObjectItem(p_cmd, "command");
    if (nullptr == p_item_cmd) {
        vs_log_mod_error(__MOD__, "Command field invalid/not found");
        VSL_MSG_RETURN_VX("error", "Error processing command. Discarding.");
        _state = VSL_STATE_WAITING;
        return;
    }

    /* Get the command as a string */
    c_str_cmd = cJSON_GetStringValue(p_item_cmd);
    if (nullptr == c_str_cmd) {
        vs_log_mod_error(__MOD__, "Command field invalid");
        VSL_MSG_RETURN_VX("error", "Error processing command. Discarding.");
        _state = VSL_STATE_WAITING;
        return;
    }

    str_cmd = std::string(c_str_cmd);
    if (str_cmd.empty() == true) {
        vs_log_mod_error(__MOD__, "Command field empty/null");
        VSL_MSG_RETURN_VX("error", "Error processing command. Discarding.");
        _state = VSL_STATE_WAITING;
        return;
    }
    vs_log_mod_debug(__MOD__, "Processing command %s", str_cmd.c_str());

    /* Look up and execute command handler */
    auto search = cmd_handlers_map.find(str_cmd);
    if (search != cmd_handlers_map.end()) {
        cmd_handlers_map[str_cmd](*this);
        return;
    }

    /* Handle case for which the command handler is not found */
    vs_log_mod_error(__MOD__, "Handler for command %s not found",
        str_cmd.c_str());
    VSL_MSG_RETURN_VX("error",
        "Could not find handler for command. Discarding.");
    _state = VSL_STATE_WAITING;
    return;
}

/******************************************************************************
Main finite state-machine - Simulation ongoing
******************************************************************************/
template<typename T>
void VslInteg<T>::main_sim() {
    vs_log_mod_info(__MOD__, "Simulation ongoing");

    while (!p_context->gotFinish()) {

        /* Evaluate model */
        vs_log_mod_debug(__MOD__, "Evaluate model");
        eval();

        /* An extra evaluation of gotFinish is necessary from Verilator 5.046
        as the relationship between $finish and the simulation time has been
        modified (see https://github.com/verilator/verilator/issues/7095)
        */
        if (p_context->gotFinish()) break;

        /* Check if value-based callback has been reached */
        if (check_value_callback()) {
            clear_callbacks();
            VSL_MSG_RETURN_VX("ack",
                "Reached callback - Getting back to Verisocks main loop");
            _state = VSL_STATE_WAITING;
            // TODO: maybe add p_trace->flush() here? We could also have flush
            // as a command instead?
            return;
        }

        /* If no more pending events remaining ... finish simulation */
        if (!has_events_pending()) {
            if (has_time_callback()) {
                p_context->time(cb_time);
                b_eval_required = true;
                if (has_value_callback()) {
                    VSL_MSG_RETURN_VX("timeout",
                        "Reached timeout without other events pending");
                } else {
                    VSL_MSG_RETURN_VX("ack",
                        "Reached callback without other events pending");
                }
                clear_callbacks();
                _state = VSL_STATE_WAITING;
                // TODO: maybe add p_trace->flush() here?
                return;
            }
            vs_log_mod_warning(
                __MOD__,
                "Exiting without $finish; no events nor callbacks left");
            break;
        }

        /* If there is a time-based callback */
        if (has_time_callback() && (next_event_time() >= cb_time)) {
            p_context->time(cb_time);
            b_eval_required = true;
            if (has_value_callback()) {
                VSL_MSG_RETURN_VX("timeout",
                    "Reached timeout - Getting back to Verisocks main loop");
            } else {
                VSL_MSG_RETURN_VX("ack",
                    "Reached callback - Getting back to Verisocks main loop");
            }
            clear_callbacks();
            _state = VSL_STATE_WAITING;
            // TODO: maybe add p_trace->flush() here?
            return;
        }

        /* Advance time to the next time to be evaluated */
        p_context->time(next_event_time());
        b_eval_required = true;
    }
    /* If there is a callback hanging, it means that the Verisocks client is
    expecting a return message... in this case, an error is returned */
    if (has_callback()) {
        VSL_MSG_RETURN_VX("error",
            "Exiting Verisocks due to end of simulation");
    }
    _state = VSL_STATE_SIM_FINISH;
    return;
}

/******************************************************************************
Main finite state-machine - Simulation finishing
******************************************************************************/
template<typename T>
void VslInteg<T>::main_sim_finish() {
    eval();
    p_model->final();
    p_context->statsPrintSummary();
    _state = VSL_STATE_EXIT;
    return;
}

/******************************************************************************
Wrapper simulation management functions
******************************************************************************/
template<typename T>
void VslInteg<T>::eval() {
    if (b_eval_required) {
        if (hook) hook(VSL_EVT_PRE_EVAL, this);
        clock_map.eval(p_context->time());
        p_model->eval();
        if (hook) hook(VSL_EVT_POST_EVAL, this);
        b_eval_required = false;
    }
    //#ifdef DUMP_FILE
    //p_trace->dump(p_context->time());
    //#endif
}

template<typename T>
const bool VslInteg<T>::has_events_pending() const {
    #ifdef VSL_TIMING
    return p_model->eventsPending() || clock_map.has_next_event();
    #else
    return clock_map.has_next_event();
    #endif
}

template<typename T>
const vsl_time_t VslInteg<T>::next_event_time() const {
    #ifdef VSL_TIMING
    if (clock_map.has_next_event()) {
        if (clock_map.get_next_event() <= p_model->nextTimeSlot()) {
            return clock_map.get_next_event();
        }
    }
    return p_model->nextTimeSlot();
    #else
    return clock_map.get_next_event();
    #endif
}

/******************************************************************************
Callbacks management
******************************************************************************/
template<typename T>
int VslInteg<T>::register_value_callback(const char* path, const double value)
{
    if (b_has_value_callback) {
        vs_log_mod_error(__MOD__, "Could not register new value callback as \
another callback is already registered - Discarding");
        return -1;
    }
    cb_value_path = std::string(path);
    if (nullptr == get_registered_variable(cb_value_path)) {
        vs_log_mod_error(__MOD__, "Could not register new value callback - \
Path not found in registered variables - Discarding");
        return -1;
    }
    cb_value = value;
    cb_prev_value = get_registered_variable(cb_value_path)->get_value();
    b_has_value_callback = true;
    b_has_change_only_callback = false;
    return 0;
}

template<typename T>
int VslInteg<T>::register_time_callback(vsl_time_t time)
{
    if (b_has_time_callback) {
        vs_log_mod_error(__MOD__, "Could not register new time callback as \
another callback is already registered - Discarding");
        return -1;
    }
    if (time <= p_context->time()) {
        vs_log_mod_error(__MOD__, "Could not register new time callback - \
Time value is not in the future - Discarding");
        return -1;
    }
    cb_time = time;
    b_has_time_callback = true;
    return 0;
}

template<typename T>
const bool VslInteg<T>::check_value_callback() {
    if (has_value_callback()) {
        auto p_var = get_registered_variable(cb_value_path);
        switch (p_var->get_type()) {
            case VSL_TYPE_SCALAR: {
                /* Only a change of value can trigger the callback, as with
                the VPI cbValueChange callback reason: a variable which
                already has the target value at registration time has to
                change and come back to it */
                const double value = p_var->get_value();
                const bool changed = (value != cb_prev_value);
                cb_prev_value = value;
                if (b_has_change_only_callback) return changed;
                return changed && (value == cb_value);
            }
            case VSL_TYPE_EVENT:
                if (p_var->get_value() == 1.0f) return true;
                return false;
            default:
                vs_log_mod_warning(__MOD__, "Value callback not supported \
with this type of variable - Discarding");
                return false;
        }
    }
    return false;
}

/******************************************************************************
Utility functions
******************************************************************************/
/**
 * @brief Get Verilated variable from path
 *
 * @param str_path Variable path
 * @return (VerilatedVar*) Pointer to variable
 */
template<typename T>
VerilatedVar* VslInteg<T>::get_var(std::string str_path) {

    /* Known limitations/issues
    - Events cannot be distinguished!
    - VerilatedVar uses void pointers with concerns about type safety
    */

    /* Extract scope and variable paths */
    std::string str_scope(p_model->hierName());
    std::string str_var;
    if (str_path.find_last_of(".") != str_path.npos) {
        str_scope += std::string(".");
        str_scope += str_path.substr(0, str_path.find_last_of("."));
        str_var = str_path.substr(str_path.find_last_of(".") + 1);
    } else {
        str_var = str_path;
    }

    const VerilatedScope* p_xscope = p_context->scopeFind(str_scope.c_str());
    if (nullptr == p_xscope) {
        vs_log_mod_error(
            __MOD__, "Could not find scope %s", str_scope.c_str());
        return nullptr;
    }
    VerilatedVar* p_xvar = p_xscope->varFind(str_var.c_str());
    if (nullptr == p_xvar) {
        vs_log_mod_error(
            __MOD__, "Could not find variable %s", str_var.c_str());
        return nullptr;
    }
    return p_xvar;
}

} //namespace vsl

#endif //VSL_INTEG_HPP
//EOF
