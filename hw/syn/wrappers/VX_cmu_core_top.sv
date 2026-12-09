`include "VX_define.vh"

module VX_cmu_core_top import VX_gpu_pkg::*; #(
    parameter NUM_CLIENTS = `VX_CFG_SOCKET_SIZE,
    parameter CORE_BITS = `LOG2UP(NUM_CLIENTS)
) (
    input wire clk,
    input wire reset,
    input wire req_valid,
    output wire req_ready,
    input wire [CORE_BITS-1:0] req_core,
    input wire [11:0] req_addr,
    input wire req_write,
    input wire [31:0] req_data,
    input wire [3:0] req_byteen,
    output wire rsp_valid,
    input wire rsp_ready,
    output wire [31:0] rsp_data,
    input wire dxa_valid,
    output wire dxa_ready,
    input wire [31:0] dxa_addr,
    input wire [255:0] dxa_data,
    input wire [31:0] dxa_byteen,
    input wire dxa_last,
    output wire sync_valid,
    input wire sync_ready,
    output wire [CORE_BITS-1:0] sync_core,
    input wire sync_done,
    output wire mem_req_valid,
    input wire mem_req_ready,
    output wire mem_req_rw,
    output wire [`VX_CFG_MEM_ADDR_WIDTH-7:0] mem_req_addr,
    output wire [511:0] mem_req_data,
    output wire [63:0] mem_req_byteen,
    input wire mem_rsp_valid,
    output wire mem_rsp_ready,
    output wire busy
);
    VX_mem_bus_if #(.DATA_SIZE(64)) mem_bus_if();
    assign mem_req_valid = mem_bus_if.req_valid;
    assign mem_bus_if.req_ready = mem_req_ready;
    assign mem_req_rw = mem_bus_if.req_data.rw;
    assign mem_req_addr = mem_bus_if.req_data.addr;
    assign mem_req_data = mem_bus_if.req_data.data;
    assign mem_req_byteen = mem_bus_if.req_data.byteen;
    assign mem_bus_if.rsp_valid = mem_rsp_valid;
    assign mem_bus_if.rsp_data = '0;
    assign mem_rsp_ready = mem_bus_if.rsp_ready;
    VX_cmu_core #(.NUM_CLIENTS(NUM_CLIENTS)) cmu (.*);
endmodule
