`include "VX_define.vh"

module VX_cmu_core import VX_gpu_pkg::*; #(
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
    VX_mem_bus_if.master mem_bus_if,
    output wire busy
);
    wire cmd_valid, cmd_ready, done_valid, done_ready, command_busy;
    wire [CORE_BITS-1:0] cmd_core;
    wire [31:0] cmd_opcode, done_error;
    wire [`VX_CMU_DESC_WORDS-1:0][31:0] words;
    wire [1:0] landed, locked;
    wire ingress_error, sequencer_error, datapath_error, cwriter_error;
    wire protocol_error = ingress_error || sequencer_error || datapath_error || cwriter_error;
    wire [31:0] rsp_error, rsp_id;
    `UNUSED_VAR ({rsp_error, rsp_id})

    wire prefetch_valid, prefetch_ready, prefetch_slot;
    wire [31:0] prefetch_m;
    VX_cmu_cmd #(.NUM_CLIENTS(NUM_CLIENTS)) frontend (
        .clk(clk), .reset(reset),
        .req_valid(req_valid), .req_ready(req_ready), .req_core(req_core),
        .req_id(32'b0), .req_addr(req_addr), .req_write(req_write),
        .req_data(req_data), .req_byteen(req_byteen),
        .rsp_valid(rsp_valid), .rsp_ready(rsp_ready), .rsp_id(rsp_id),
        .rsp_data(rsp_data), .rsp_error(rsp_error),
        .cmd_valid(cmd_valid), .cmd_ready(cmd_ready), .cmd_core(cmd_core),
        .cmd_opcode(cmd_opcode), .cmd_words(words),
        .done_valid(done_valid), .done_ready(done_ready), .done_error(done_error),
        .slot_status({28'b0, locked, landed}), .protocol_error(protocol_error), .busy(command_busy),
        .prefetch_valid(prefetch_valid), .prefetch_ready(prefetch_ready),
        .prefetch_slot(prefetch_slot), .prefetch_m(prefetch_m)
    );

    wire load_op = cmd_opcode == `VX_CMU_OP_LOAD;
    wire fence_op = cmd_opcode == `VX_CMU_OP_FENCE;
    wire epilogue_op = cmd_opcode == `VX_CMU_OP_EPILOGUE;
    wire engine_op = cmd_opcode == `VX_CMU_OP_COMPUTE || cmd_opcode == `VX_CMU_OP_STORE || epilogue_op;
    wire load_ok = words[`VX_CMU_DESC_SLOT] < 2 && words[`VX_CMU_DESC_M] != 0
        && words[`VX_CMU_DESC_M] <= `VX_CFG_CMU_TILE_M;
    wire [63:0] dst = {words[`VX_CMU_DESC_DST_HI], words[`VX_CMU_DESC_DST_LO]};
    wire [63:0] dst_end = dst + 64'(words[`VX_CMU_DESC_M]) * 64'(words[`VX_CMU_DESC_STRIDE]);
    wire store_ok = dst >= `VX_MEM_USER_BASE_ADDR && dst_end > dst
        && (dst_end >> `VX_CFG_MEM_ADDR_WIDTH) == 0;
    wire epilogue_ok = `VX_CFG_CMU_EPILOGUE_ENABLED != 0 && store_ok
        && words[`VX_CMU_DESC_SLOT] < 2 && words[`VX_CMU_DESC_M] != 0
        && words[`VX_CMU_DESC_M] <= `VX_CFG_CMU_TILE_M
        && (64'(words[`VX_CMU_DESC_ACC]) + 64'(words[`VX_CMU_DESC_M]) * 4) <= (`VX_CFG_CMU_ACC_SIZE / 64)
        && dst[5:0] == 0 && words[`VX_CMU_DESC_STRIDE][5:0] == 0
        && words[`VX_CMU_DESC_STRIDE] >= 128;
    wire bad_args = (epilogue_op && !epilogue_ok) || (load_op && !load_ok) || (cmd_opcode == `VX_CMU_OP_STORE && !store_ok)
        || (| words[`VX_CMU_DESC_WORDS-1:9]);
    wire fill_ready, engine_ready, completion_valid;
    wire [31:0] completion_error, completion_tag;
    wire engine_busy;
    `UNUSED_VAR ({completion_tag, engine_busy})
    reg local_done, fence_pending, fence_sent;
    reg [31:0] local_error;
    wire writes_empty;
    wire cmd_fire = cmd_valid && cmd_ready;

    assign busy = command_busy || !writes_empty;
    wire normal_fill = cmd_valid && load_op && !bad_args;
    assign prefetch_ready = !normal_fill && fill_ready;
    assign cmd_ready = bad_args || (load_op ? fill_ready : (fence_op || engine_ready));
    assign done_valid = local_done || completion_valid;
    assign done_error = local_done ? local_error : completion_error;
    assign sync_valid = fence_pending && !fence_sent && writes_empty;
    assign sync_core = cmd_core;

    wire cw_valid, cw_ready, cw_rw;
    wire [`VX_CFG_MEM_ADDR_WIDTH-7:0] cw_addr;
    wire [511:0] cw_data;
    wire [63:0] cw_byteen;
    `UNUSED_VAR (cw_rw)
    VX_cmu_engine engine (
        .clk(clk), .reset(reset),
        .fill_valid(normal_fill || prefetch_valid), .fill_ready(fill_ready),
        .fill_slot(normal_fill ? words[`VX_CMU_DESC_SLOT][0] : prefetch_slot),
        .fill_m(normal_fill ? words[`VX_CMU_DESC_M] : prefetch_m),
        .dxa_valid(dxa_valid), .dxa_ready(dxa_ready), .dxa_addr(dxa_addr),
        .dxa_data(dxa_data), .dxa_byteen(dxa_byteen), .dxa_last(dxa_last),
        .slot_landed(landed), .slot_busy(locked),
        .cmd_valid(cmd_valid && engine_op && !bad_args), .cmd_ready(engine_ready),
        .cmd_opcode(cmd_opcode), .cmd_tag(words[`VX_CMU_DESC_TAG]),
        .cmd_slot(words[`VX_CMU_DESC_SLOT]), .cmd_m(words[`VX_CMU_DESC_M]),
        .cmd_acc_addr(words[`VX_CMU_DESC_ACC]), .cmd_accumulate(words[`VX_CMU_DESC_ACCUMULATE][0]),
        .cmd_n_chunks(words[`VX_CMU_DESC_NCHUNKS]), .cmd_dst_addr(dst),
        .cmd_dst_stride(words[`VX_CMU_DESC_STRIDE]),
        .completion_valid(completion_valid), .completion_ready(done_ready),
        .completion_tag(completion_tag), .completion_error(completion_error), .busy(engine_busy),
        .mem_req_valid(cw_valid), .mem_req_ready(cw_ready), .mem_req_rw(cw_rw),
        .mem_req_addr(cw_addr), .mem_req_data(cw_data), .mem_req_byteen(cw_byteen),
        .ingress_error(ingress_error), .sequencer_error(sequencer_error),
        .datapath_error(datapath_error), .cwriter_error(cwriter_error)
    );

    VX_cmu_write_window #(
        .ADDR_W (`VX_CFG_MEM_ADDR_WIDTH - 6)
    ) write_window (
        .clk           (clk),
        .reset         (reset),
        .write_valid   (cw_valid),
        .write_ready   (cw_ready),
        .write_addr    (cw_addr),
        .req_valid     (mem_bus_if.req_valid),
        .req_ready     (mem_bus_if.req_ready),
        .req_write     (mem_bus_if.req_data.rw),
        .req_addr      (mem_bus_if.req_data.addr),
        .rsp_valid     (mem_bus_if.rsp_valid),
        .rsp_ready     (mem_bus_if.rsp_ready),
        .empty         (writes_empty)
    );
    assign mem_bus_if.req_data.data = cw_data;
    assign mem_bus_if.req_data.byteen = cw_byteen;
    assign mem_bus_if.req_data.attr = '0;
    assign mem_bus_if.req_data.tag = '0;
    `UNUSED_VAR (mem_bus_if.rsp_data)

    always @(posedge clk) begin
        if (reset) begin
            local_done <= 0;
            local_error <= 0;
            fence_pending <= 0;
            fence_sent <= 0;
        end else begin
            if (local_done && done_ready) begin
                local_done <= 0;
            end
            if (cmd_fire && (load_op || bad_args)) begin
                local_done <= 1;
                local_error <= bad_args ? `VX_CMU_ERR_ARGUMENT : `VX_CMU_OK;
            end
            if (cmd_fire && fence_op && !bad_args) begin
                fence_pending <= 1;
            end
            if (sync_valid && sync_ready) begin
                fence_sent <= 1;
            end
            if (fence_sent && sync_done) begin
                fence_pending <= 0;
                fence_sent <= 0;
                local_done <= 1;
                local_error <= 0;
            end
        end
    end
endmodule
