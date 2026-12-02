// CMU boundary harness (joint): Person B's operand ingress and block
// sequencer driving Person A's datapath (operand SRAM, executor, array,
// accumulator) and C writer.
// DXA-shaped row writes go in at the ingress; COMPUTE and STORE commands go in
// at the sequencer; C rows come out as line writes on the memory port. The
// internal boundaries (ingress -> SRAM write port, sequencer -> block and
// store ops, C writer <-> accumulator read port) are brought out so the test
// can replay them into the CmuDatapath and CmuCWriter models every cycle.

`include "VX_define.vh"

module VX_cmu_boundary_top import VX_gpu_pkg::*; #(
    parameter MEM_ADDR_W = `VX_CFG_MEM_ADDR_WIDTH - 6
) (
    input  wire          clk,
    input  wire          reset,

    // ingress: slot reservation and DXA row writes
    input  wire          fill_valid,
    output wire          fill_ready,
    input  wire          fill_slot,
    input  wire [31:0]   fill_m,
    input  wire          dxa_valid,
    output wire          dxa_ready,
    input  wire [31:0]   dxa_addr,
    input  wire [255:0]  dxa_data,
    input  wire [31:0]   dxa_byteen,
    input  wire          dxa_last,
    output wire [1:0]    slot_landed,
    output wire [1:0]    slot_busy,

    // sequencer commands and completions
    input  wire          cmd_valid,
    output wire          cmd_ready,
    input  wire [31:0]   cmd_opcode,
    input  wire [31:0]   cmd_tag,
    input  wire [31:0]   cmd_slot,
    input  wire [31:0]   cmd_m,
    input  wire [31:0]   cmd_acc_addr,
    input  wire          cmd_accumulate,
    input  wire [31:0]   cmd_n_chunks,
    input  wire [63:0]   cmd_dst_addr,
    input  wire [31:0]   cmd_dst_stride,
    output wire          completion_valid,
    input  wire          completion_ready,
    output wire [31:0]   completion_tag,
    output wire [31:0]   completion_error,
    output wire          busy,

    // accumulator read for the test (the C writer has priority)
    input  wire          acc_rd_valid,
    output wire          acc_rd_ready,
    input  wire [8:0]    acc_rd_row,
    output wire [511:0]  acc_rd_data,

    // C writer memory port (line writes)
    output wire                  mem_req_valid,
    input  wire                  mem_req_ready,
    output wire                  mem_req_rw,
    output wire [MEM_ADDR_W-1:0] mem_req_addr,
    output wire [511:0]          mem_req_data,
    output wire [63:0]           mem_req_byteen,

    // observed boundaries
    output wire          obs_wr_valid,
    output wire          obs_wr_ready,
    output wire [10:0]   obs_wr_addr,
    output wire [255:0]  obs_wr_data,
    output wire [31:0]   obs_wr_byteen,
    output wire          obs_block_valid,
    output wire          obs_block_ready,
    output wire [31:0]   obs_block_a_addr,
    output wire [31:0]   obs_block_a_stride,
    output wire [31:0]   obs_block_b_addr,
    output wire [31:0]   obs_block_b_stride,
    output wire [31:0]   obs_block_acc_addr,
    output wire [31:0]   obs_block_acc_stride,
    output wire [31:0]   obs_block_m,
    output wire          obs_block_accumulate,
    output wire [31:0]   obs_block_tag,
    output wire          obs_done_valid,
    output wire [31:0]   obs_done_tag,
    output wire          obs_acc_rd_valid,     // datapath read port, after the mux
    output wire [8:0]    obs_acc_rd_row,
    output wire          obs_store_valid,
    output wire          obs_store_ready,
    output wire [31:0]   obs_store_acc_addr,
    output wire [31:0]   obs_store_acc_stride,
    output wire [31:0]   obs_store_m,
    output wire [31:0]   obs_store_n_chunks,
    output wire [63:0]   obs_store_dst_addr,
    output wire [31:0]   obs_store_dst_stride,
    output wire [31:0]   obs_store_tag,
    output wire          obs_store_done_valid,
    output wire [31:0]   obs_store_done_tag,
    output wire          obs_cw_rd_valid,
    output wire [8:0]    obs_cw_rd_row,

    output wire          ingress_error,
    output wire          sequencer_error,
    output wire          datapath_error,
    output wire          cwriter_error
);
    // ingress <-> SRAM
    wire          wr_valid, wr_ready;
    wire [10:0]   wr_addr;
    wire [255:0]  wr_data;
    wire [31:0]   wr_byteen;
    // sequencer <-> ingress
    wire          acq_valid, acq_ready, acq_slot;
    wire [31:0]   acq_m;
    wire          rel_valid, rel_slot;
    // sequencer <-> datapath
    wire          block_valid, block_ready, block_accumulate;
    wire [31:0]   block_a_addr, block_a_stride, block_b_addr, block_b_stride;
    wire [31:0]   block_acc_addr, block_acc_stride, block_m, block_tag;
    wire          done_valid;
    wire [31:0]   done_tag;

    VX_cmu_operand_ingress ingress (
        .clk            (clk),
        .reset          (reset),
        .fill_valid     (fill_valid),
        .fill_ready     (fill_ready),
        .fill_slot      (fill_slot),
        .fill_m         (fill_m),
        .dxa_valid      (dxa_valid),
        .dxa_ready      (dxa_ready),
        .dxa_addr       (dxa_addr),
        .dxa_data       (dxa_data),
        .dxa_byteen     (dxa_byteen),
        .dxa_last       (dxa_last),
        .wr_valid       (wr_valid),
        .wr_ready       (wr_ready),
        .wr_addr        (wr_addr),
        .wr_data        (wr_data),
        .wr_byteen      (wr_byteen),
        .acquire_valid  (acq_valid),
        .acquire_ready  (acq_ready),
        .acquire_slot   (acq_slot),
        .acquire_m      (acq_m),
        .release_valid  (rel_valid),
        .release_slot   (rel_slot),
        .slot_landed    (slot_landed),
        .slot_busy      (slot_busy),
        .protocol_error (ingress_error)
    );

    // sequencer <-> C writer
    wire          store_valid, store_ready;
    wire [31:0]   store_acc_addr, store_acc_stride, store_m, store_n_chunks, store_dst_stride, store_tag;
    wire [63:0]   store_dst_addr;
    wire          store_done_valid;
    wire [31:0]   store_done_tag;
    wire [31:0]   completion_core;
    `UNUSED_VAR (completion_core)
    // accumulator read port: C writer first, then the test
    wire          cw_rd_valid, dp_rd_ready;
    wire [8:0]    cw_rd_row;
    wire          dp_rd_valid = cw_rd_valid || acc_rd_valid;
    wire [8:0]    dp_rd_row   = cw_rd_valid ? cw_rd_row : acc_rd_row;
    assign acc_rd_ready = dp_rd_ready && !cw_rd_valid;

    VX_cmu_sequencer sequencer (
        .clk                (clk),
        .reset              (reset),
        .cmd_valid          (cmd_valid),
        .cmd_ready          (cmd_ready),
        .cmd_opcode         (cmd_opcode),
        .cmd_core           (32'd0),
        .cmd_tag            (cmd_tag),
        .cmd_slot           (cmd_slot),
        .cmd_m              (cmd_m),
        .cmd_acc_addr       (cmd_acc_addr),
        .cmd_accumulate     (cmd_accumulate),
        .cmd_n_chunks       (cmd_n_chunks),
        .cmd_dst_addr       (cmd_dst_addr),
        .cmd_dst_stride     (cmd_dst_stride),
        .slot_acquire_valid (acq_valid),
        .slot_acquire_ready (acq_ready),
        .slot_acquire_id    (acq_slot),
        .slot_acquire_m     (acq_m),
        .slot_release_valid (rel_valid),
        .slot_release_id    (rel_slot),
        .block_valid        (block_valid),
        .block_ready        (block_ready),
        .block_a_addr       (block_a_addr),
        .block_a_stride     (block_a_stride),
        .block_b_addr       (block_b_addr),
        .block_b_stride     (block_b_stride),
        .block_acc_addr     (block_acc_addr),
        .block_acc_stride   (block_acc_stride),
        .block_m            (block_m),
        .block_accumulate   (block_accumulate),
        .block_tag          (block_tag),
        .block_done_valid   (done_valid),
        .block_done_tag     (done_tag),
        .store_valid        (store_valid),
        .store_ready        (store_ready),
        .store_acc_addr     (store_acc_addr),
        .store_acc_stride   (store_acc_stride),
        .store_m            (store_m),
        .store_n_chunks     (store_n_chunks),
        .store_dst_addr     (store_dst_addr),
        .store_dst_stride   (store_dst_stride),
        .store_tag          (store_tag),
        .store_done_valid   (store_done_valid),
        .store_done_tag     (store_done_tag),
        .completion_valid   (completion_valid),
        .completion_ready   (completion_ready),
        .completion_core    (completion_core),
        .completion_tag     (completion_tag),
        .completion_error   (completion_error),
        .busy               (busy),
        .protocol_error     (sequencer_error)
    );

    VX_cmu_datapath #(
        .DIM        (`VX_CFG_CMU_DIM),
        .TILE_M     (`VX_CFG_CMU_TILE_M),
        .SPAD_SIZE  (`VX_CFG_CMU_SPAD_SIZE),
        .SPAD_BANKS (`VX_CFG_CMU_SPAD_BANKS),
        .ACC_SIZE   (`VX_CFG_CMU_ACC_SIZE)
    ) datapath (
        .clk              (clk),
        .reset            (reset),
        .wr_valid         (wr_valid),
        .wr_ready         (wr_ready),
        .wr_addr          (wr_addr),
        .wr_data          (wr_data),
        .wr_byteen        (wr_byteen),
        .block_valid      (block_valid),
        .block_ready      (block_ready),
        .block_a_addr     (block_a_addr),
        .block_a_stride   (block_a_stride),
        .block_b_addr     (block_b_addr),
        .block_b_stride   (block_b_stride),
        .block_acc_addr   (block_acc_addr),
        .block_acc_stride (block_acc_stride),
        .block_m          (block_m),
        .block_accumulate (block_accumulate),
        .block_tag        (block_tag),
        .block_done_valid (done_valid),
        .block_done_tag   (done_tag),
        .acc_rd_valid     (dp_rd_valid),
        .acc_rd_ready     (dp_rd_ready),
        .acc_rd_row       (dp_rd_row),
        .acc_rd_data      (acc_rd_data),
        .protocol_error   (datapath_error)
    );

    VX_mem_bus_if #(
        .DATA_SIZE (64),
        .TAG_WIDTH (UUID_WIDTH + 1)
    ) cw_mem_bus_if();

    wire cw_busy;
    `UNUSED_VAR (cw_busy)

    VX_cmu_cwriter #(
        .DIM        (`VX_CFG_CMU_DIM),
        .TILE_M     (`VX_CFG_CMU_TILE_M),
        .N_CHUNKS   (`VX_CFG_CMU_TILE_N / `VX_CFG_CMU_DIM),
        .ACC_ROWS   (`VX_CFG_CMU_ACC_SIZE / 64),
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
        .acc_rd_valid     (cw_rd_valid),
        .acc_rd_ready     (dp_rd_ready),
        .acc_rd_row       (cw_rd_row),
        .acc_rd_data      (acc_rd_data),
        .mem_bus_if       (cw_mem_bus_if),
        .busy             (cw_busy),
        .protocol_error   (cwriter_error)
    );

    assign mem_req_valid           = cw_mem_bus_if.req_valid;
    assign cw_mem_bus_if.req_ready = mem_req_ready;
    assign mem_req_rw              = cw_mem_bus_if.req_data.rw;
    assign mem_req_addr            = cw_mem_bus_if.req_data.addr;
    assign mem_req_data            = cw_mem_bus_if.req_data.data;
    assign mem_req_byteen          = cw_mem_bus_if.req_data.byteen;
    assign cw_mem_bus_if.rsp_valid = 1'b0;
    assign cw_mem_bus_if.rsp_data  = '0;
    `UNUSED_VAR ({cw_mem_bus_if.req_data.attr, cw_mem_bus_if.req_data.tag, cw_mem_bus_if.rsp_ready})

    assign obs_wr_valid         = wr_valid;
    assign obs_wr_ready         = wr_ready;
    assign obs_wr_addr          = wr_addr;
    assign obs_wr_data          = wr_data;
    assign obs_wr_byteen        = wr_byteen;
    assign obs_block_valid      = block_valid;
    assign obs_block_ready      = block_ready;
    assign obs_block_a_addr     = block_a_addr;
    assign obs_block_a_stride   = block_a_stride;
    assign obs_block_b_addr     = block_b_addr;
    assign obs_block_b_stride   = block_b_stride;
    assign obs_block_acc_addr   = block_acc_addr;
    assign obs_block_acc_stride = block_acc_stride;
    assign obs_block_m          = block_m;
    assign obs_block_accumulate = block_accumulate;
    assign obs_block_tag        = block_tag;
    assign obs_done_valid       = done_valid;
    assign obs_done_tag         = done_tag;
    assign obs_acc_rd_valid     = dp_rd_valid;
    assign obs_acc_rd_row       = dp_rd_row;
    assign obs_store_valid      = store_valid;
    assign obs_store_ready      = store_ready;
    assign obs_store_acc_addr   = store_acc_addr;
    assign obs_store_acc_stride = store_acc_stride;
    assign obs_store_m          = store_m;
    assign obs_store_n_chunks   = store_n_chunks;
    assign obs_store_dst_addr   = store_dst_addr;
    assign obs_store_dst_stride = store_dst_stride;
    assign obs_store_tag        = store_tag;
    assign obs_store_done_valid = store_done_valid;
    assign obs_store_done_tag   = store_done_tag;
    assign obs_cw_rd_valid      = cw_rd_valid;
    assign obs_cw_rd_row        = cw_rd_row;

endmodule
