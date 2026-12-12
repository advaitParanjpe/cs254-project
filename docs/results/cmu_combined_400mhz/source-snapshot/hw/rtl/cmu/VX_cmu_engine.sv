`include "VX_define.vh"

module VX_cmu_engine import VX_gpu_pkg::*; #(
    parameter MEM_ADDR_W = `VX_CFG_MEM_ADDR_WIDTH - 6
) (
    input  wire          clk,
    input  wire          reset,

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

    output wire                  mem_req_valid,
    input  wire                  mem_req_ready,
    output wire                  mem_req_rw,
    output wire [MEM_ADDR_W-1:0] mem_req_addr,
    output wire [511:0]          mem_req_data,
    output wire [63:0]           mem_req_byteen,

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

    wire is_epilogue = cmd_opcode == `VX_CMU_OP_EPILOGUE;
    wire ep_ready, ep_done, ep_busy, ep_acc_valid, ep_operand_valid, ep_operand_last, ep_mem_valid;
    wire [31:0] ep_tag, ep_operand_addr;
    wire [8:0] ep_acc_row;
    wire [255:0] ep_operand_data;
    wire [MEM_ADDR_W-1:0] ep_mem_addr;
    wire [511:0] ep_mem_data;
    wire ingress_ready, seq_ready, seq_done, seq_busy;
    wire [31:0] seq_tag, seq_error;
    assign dxa_ready = !ep_busy && ingress_ready;
    assign cmd_ready = is_epilogue ? ep_ready : seq_ready;
    assign completion_valid = ep_done || seq_done;
    assign completion_tag = ep_done ? ep_tag : seq_tag;
    assign completion_error = ep_done ? 32'b0 : seq_error;
    assign busy = ep_busy || seq_busy;

    VX_cmu_operand_ingress ingress (
        .clk            (clk),
        .reset          (reset),
        .fill_valid     (fill_valid),
        .fill_ready     (fill_ready),
        .fill_slot      (fill_slot),
        .fill_m         (fill_m),
        .dxa_valid      (ep_busy ? ep_operand_valid : dxa_valid),
        .dxa_ready      (ingress_ready),
        .dxa_addr       (ep_busy ? ep_operand_addr : dxa_addr),
        .dxa_data       (ep_busy ? ep_operand_data : dxa_data),
        .dxa_byteen     (ep_busy ? 32'hffffffff : dxa_byteen),
        .dxa_last       (ep_busy ? ep_operand_last : dxa_last),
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
    wire          cw_rd_valid, dp_rd_ready;
    wire [8:0]    cw_rd_row;
    wire          dp_rd_valid = ep_busy ? ep_acc_valid : cw_rd_valid;
    wire [8:0]    dp_rd_row = ep_busy ? ep_acc_row : cw_rd_row;
    wire [511:0]  acc_rd_data;

    VX_cmu_sequencer sequencer (
        .clk                (clk),
        .reset              (reset),
        .cmd_valid          (cmd_valid && !is_epilogue),
        .cmd_ready          (seq_ready),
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
        .completion_valid   (seq_done),
        .completion_ready   (completion_ready),
        .completion_core    (completion_core),
        .completion_tag     (seq_tag),
        .completion_error   (seq_error),
        .busy               (seq_busy),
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
        .acc_rd_ready     (dp_rd_ready && !ep_busy),
        .acc_rd_row       (cw_rd_row),
        .acc_rd_data      (acc_rd_data),
        .mem_bus_if       (cw_mem_bus_if),
        .busy             (cw_busy),
        .protocol_error   (cwriter_error)
    );

    assign mem_req_valid           = ep_busy ? ep_mem_valid : cw_mem_bus_if.req_valid;
    assign cw_mem_bus_if.req_ready = mem_req_ready && !ep_busy;
    assign mem_req_rw              = 1'b1;
    assign mem_req_addr            = ep_busy ? ep_mem_addr : cw_mem_bus_if.req_data.addr;
    assign mem_req_data            = ep_busy ? ep_mem_data : cw_mem_bus_if.req_data.data;
    assign mem_req_byteen          = '1;
    assign cw_mem_bus_if.rsp_valid = 1'b0;
    assign cw_mem_bus_if.rsp_data  = '0;
    `UNUSED_VAR ({cw_mem_bus_if.req_data.rw, cw_mem_bus_if.req_data.byteen, cw_mem_bus_if.req_data.attr, cw_mem_bus_if.req_data.tag, cw_mem_bus_if.rsp_ready})

    if (`VX_CFG_CMU_EPILOGUE_ENABLED != 0) begin : g_epilogue
        `STATIC_ASSERT(`VX_CFG_CMU_TILE_K == 64 && `VX_CFG_CMU_TILE_N == 64, ("CMU epilogue requires width 64"))
        VX_cmu_epilogue #(
            .ADDR_W (MEM_ADDR_W)
        ) epilogue (
            .clk           (clk),
            .reset         (reset),
            .cmd_valid     (cmd_valid && is_epilogue),
            .cmd_ready     (ep_ready),
            .cmd_slot      (cmd_slot[0]),
            .cmd_m         (cmd_m),
            .cmd_acc       (cmd_acc_addr),
            .cmd_dst       (cmd_dst_addr),
            .cmd_stride    (cmd_dst_stride),
            .cmd_tag       (cmd_tag),
            .done_valid    (ep_done),
            .done_ready    (completion_ready),
            .done_tag      (ep_tag),
            .busy          (ep_busy),
            .acc_valid     (ep_acc_valid),
            .acc_ready     (dp_rd_ready),
            .acc_row       (ep_acc_row),
            .acc_data      (acc_rd_data),
            .operand_valid (ep_operand_valid),
            .operand_ready (ingress_ready),
            .operand_addr  (ep_operand_addr),
            .operand_data  (ep_operand_data),
            .operand_last  (ep_operand_last),
            .mem_valid     (ep_mem_valid),
            .mem_ready     (mem_req_ready),
            .mem_addr      (ep_mem_addr),
            .mem_data      (ep_mem_data)
        );
    end else begin : g_no_epilogue
        assign {ep_ready, ep_done, ep_busy, ep_acc_valid, ep_operand_valid,
                ep_operand_last, ep_mem_valid, ep_tag, ep_operand_addr,
                ep_acc_row, ep_operand_data, ep_mem_addr, ep_mem_data} = '0;
    end
endmodule
