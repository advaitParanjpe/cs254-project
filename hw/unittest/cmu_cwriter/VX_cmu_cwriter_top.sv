// Test wrapper: VX_cmu_cwriter with its memory-bus interface brought out as
// plain ports.

`include "VX_define.vh"

module VX_cmu_cwriter_top import VX_gpu_pkg::*; #(
    parameter DIM        = `VX_CFG_CMU_DIM,
    parameter LINE_BYTES = DIM * 4,
    parameter MEM_ADDR_W = `VX_CFG_MEM_ADDR_WIDTH - `CLOG2(LINE_BYTES),
    parameter MEM_TAG_W  = UUID_WIDTH + 1
) (
    input  wire                  clk,
    input  wire                  reset,

    input  wire                  store_valid,
    output wire                  store_ready,
    input  wire [31:0]           store_acc_addr,
    input  wire [31:0]           store_acc_stride,
    input  wire [31:0]           store_m,
    input  wire [31:0]           store_n_chunks,
    input  wire [63:0]           store_dst_addr,
    input  wire [31:0]           store_dst_stride,
    input  wire [31:0]           store_tag,
    output wire                  store_done_valid,
    output wire [31:0]           store_done_tag,

    output wire                  acc_rd_valid,
    input  wire                  acc_rd_ready,
    output wire [8:0]            acc_rd_row,
    input  wire [DIM*32-1:0]     acc_rd_data,

    output wire                  mem_req_valid,
    input  wire                  mem_req_ready,
    output wire                  mem_req_rw,
    output wire [MEM_ADDR_W-1:0] mem_req_addr,
    output wire [DIM*32-1:0]     mem_req_data,
    output wire [LINE_BYTES-1:0] mem_req_byteen,
    output wire                  mem_req_attr_zero,
    output wire                  mem_req_tag_zero,
    output wire                  mem_rsp_ready,

    output wire                  busy,
    output wire                  protocol_error
);
    VX_mem_bus_if #(
        .DATA_SIZE (LINE_BYTES),
        .TAG_WIDTH (MEM_TAG_W)
    ) mem_bus_if();

    VX_cmu_cwriter #(
        .DIM        (DIM),
        .TILE_M     (`VX_CFG_CMU_TILE_M),
        .N_CHUNKS   (`VX_CFG_CMU_TILE_N / DIM),
        .ACC_ROWS   (`VX_CFG_CMU_ACC_SIZE / LINE_BYTES),
        .MEM_ADDR_W (MEM_ADDR_W)
    ) cwriter (
        .clk              (clk),
        .reset            (reset),
        .store_valid      (store_valid),
        .store_ready      (store_ready),
        .store_acc_addr   (store_acc_addr),
        .store_acc_stride (store_acc_stride),
        .store_m          (store_m),
        .store_n_chunks   (store_n_chunks),
        .store_dst_addr   (store_dst_addr),
        .store_dst_stride (store_dst_stride),
        .store_tag        (store_tag),
        .store_done_valid (store_done_valid),
        .store_done_tag   (store_done_tag),
        .acc_rd_valid     (acc_rd_valid),
        .acc_rd_ready     (acc_rd_ready),
        .acc_rd_row       (acc_rd_row),
        .acc_rd_data      (acc_rd_data),
        .mem_bus_if       (mem_bus_if),
        .busy             (busy),
        .protocol_error   (protocol_error)
    );

    assign mem_req_valid     = mem_bus_if.req_valid;
    assign mem_bus_if.req_ready = mem_req_ready;
    assign mem_req_rw        = mem_bus_if.req_data.rw;
    assign mem_req_addr      = mem_bus_if.req_data.addr;
    assign mem_req_data      = mem_bus_if.req_data.data;
    assign mem_req_byteen    = mem_bus_if.req_data.byteen;
    assign mem_req_attr_zero = (mem_bus_if.req_data.attr == '0);
    assign mem_req_tag_zero  = (mem_bus_if.req_data.tag == '0);
    assign mem_rsp_ready     = mem_bus_if.rsp_ready;
    assign mem_bus_if.rsp_valid = 1'b0;
    assign mem_bus_if.rsp_data  = '0;

endmodule
