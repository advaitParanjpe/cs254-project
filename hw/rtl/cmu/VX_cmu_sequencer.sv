`include "VX_platform.vh"
`include "VX_config.vh"
`include "VX_types.vh"

module VX_cmu_sequencer #(
    parameter QUEUE_DEPTH = `VX_CFG_CMU_SEQ_QUEUE_DEPTH,
    parameter TILE_M      = `VX_CFG_CMU_TILE_M,
    parameter TILE_N      = `VX_CFG_CMU_TILE_N,
    parameter TILE_K      = `VX_CFG_CMU_TILE_K,
    parameter SPAD_SIZE   = `VX_CFG_CMU_SPAD_SIZE,
    parameter ACC_SIZE    = `VX_CFG_CMU_ACC_SIZE
) (
    input  wire        clk,
    input  wire        reset,
    input  wire        cmd_valid,
    output wire        cmd_ready,
    input  wire [31:0] cmd_opcode,
    input  wire [31:0] cmd_core,
    input  wire [31:0] cmd_tag,
    input  wire [31:0] cmd_slot,
    input  wire [31:0] cmd_m,
    input  wire [31:0] cmd_acc_addr,
    input  wire        cmd_accumulate,
    input  wire [31:0] cmd_n_chunks,
    input  wire [63:0] cmd_dst_addr,
    input  wire [31:0] cmd_dst_stride,
    output wire        slot_acquire_valid,
    input  wire        slot_acquire_ready,
    output wire        slot_acquire_id,
    output wire [31:0] slot_acquire_m,
    output wire        slot_release_valid,
    output wire        slot_release_id,
    output wire        block_valid,
    input  wire        block_ready,
    output wire [31:0] block_a_addr,
    output wire [31:0] block_a_stride,
    output wire [31:0] block_b_addr,
    output wire [31:0] block_b_stride,
    output wire [31:0] block_acc_addr,
    output wire [31:0] block_acc_stride,
    output wire [31:0] block_m,
    output wire        block_accumulate,
    output wire [31:0] block_tag,
    input  wire        block_done_valid,
    input  wire [31:0] block_done_tag,
    output wire        store_valid,
    input  wire        store_ready,
    output wire [31:0] store_acc_addr,
    output wire [31:0] store_acc_stride,
    output wire [31:0] store_m,
    output wire [31:0] store_n_chunks,
    output wire [63:0] store_dst_addr,
    output wire [31:0] store_dst_stride,
    output wire [31:0] store_tag,
    input  wire        store_done_valid,
    input  wire [31:0] store_done_tag,
    output wire        completion_valid,
    input  wire        completion_ready,
    output wire [31:0] completion_core,
    output wire [31:0] completion_tag,
    output wire [31:0] completion_error,
    output wire        busy,
    output reg         protocol_error
);
    localparam DIM = 16;
    localparam K_CHUNKS = TILE_K / DIM;
    localparam N_CHUNKS = TILE_N / DIM;
    localparam BLOCKS = K_CHUNKS * N_CHUNKS;
    localparam BANK_ROWS = SPAD_SIZE / 128;
    localparam ACC_ROWS = ACC_SIZE / 64;
    localparam INDEX_W = `CLOG2(BLOCKS + 1);
    localparam DONE_INDEX_W = `UP(`CLOG2(BLOCKS));

    `STATIC_ASSERT(QUEUE_DEPTH >= 2 && `IS_POW2(QUEUE_DEPTH), ("invalid CMU queue depth"))
    `STATIC_ASSERT(`VX_CFG_CMU_DIM == DIM && `VX_CFG_CMU_SPAD_BANKS == 4, ("CMU requires 16-wide rows and four banks"))
    `STATIC_ASSERT(TILE_M > 0 && TILE_M <= 65535, ("invalid CMU M"))
    `STATIC_ASSERT(TILE_K > 0 && TILE_K % DIM == 0 && TILE_N > 0 && TILE_N % DIM == 0, ("CMU K/N require full chunks"))
    `STATIC_ASSERT(BLOCKS > 0 && BLOCKS <= 256, ("CMU block tag index overflow"))
    `STATIC_ASSERT(SPAD_SIZE > 0 && SPAD_SIZE % 128 == 0 && `IS_POW2(BANK_ROWS), ("invalid CMU operand banks"))
    `STATIC_ASSERT(TILE_M * K_CHUNKS <= BANK_ROWS && TILE_K * N_CHUNKS <= BANK_ROWS, ("CMU operands exceed banks"))
    `STATIC_ASSERT(ACC_SIZE > 0 && ACC_SIZE % 64 == 0 && TILE_M * N_CHUNKS <= ACC_ROWS, ("CMU tile exceeds accumulator"))

    typedef struct packed {
        logic [31:0] opcode, core, tag, slot, m, acc_addr;
        logic accumulate;
        logic [31:0] n_chunks;
        logic [63:0] dst_addr;
        logic [31:0] dst_stride;
    } command_t;
    typedef enum logic [2:0] {IDLE, ACQUIRE, COMPUTE, STORE, STORE_WAIT, COMPLETE} state_t;
    state_t state;
    command_t head, active;
    wire empty, full;
    wire pop = !empty && state == IDLE;
    reg [INDEX_W-1:0] issued;
    reg [BLOCKS-1:0] finished;
    reg [23:0] generation;
    reg [31:0] error_code;
    wire [31:0] kb = 32'(issued) / N_CHUNKS;
    wire [31:0] nb = 32'(issued) % N_CHUNKS;
    wire all_finished = (issued == INDEX_W'(BLOCKS)) && (&finished);
    wire valid_block_done = state == COMPUTE
        && block_done_tag[31:8] == generation
        && 32'(block_done_tag[7:0]) < 32'(issued)
        && !finished[DONE_INDEX_W'(block_done_tag[7:0])];
    wire valid_store_done = state == STORE_WAIT && store_done_tag == store_tag;

    function automatic [31:0] validate(
        input [31:0] opcode, slot, m, acc_addr, n_chunks,
        input [63:0] dst_addr,
        input [31:0] dst_stride
    );
        reg [63:0] end_row;
        reg [64:0] end_byte;
        begin
            end_row = 64'(acc_addr) + (64'(m) - 1) * N_CHUNKS
                    + ((opcode == `VX_CMU_OP_COMPUTE) ? 64'(N_CHUNKS) : 64'(n_chunks));
            end_byte = {1'b0, dst_addr} + (65'(m) - 1) * 65'(dst_stride)
                     + 65'(n_chunks) * 64 - 1;
            validate = `VX_CMU_OK;
            if (opcode != `VX_CMU_OP_COMPUTE && opcode != `VX_CMU_OP_STORE) begin
                validate = `VX_CMU_ERR_OPCODE;
            end else if (m == 0 || m > TILE_M || end_row > 64'(ACC_ROWS)) begin
                validate = `VX_CMU_ERR_ARGUMENT;
            end else if (opcode == `VX_CMU_OP_COMPUTE) begin
                if (slot > 1) begin
                    validate = `VX_CMU_ERR_ARGUMENT;
                end
            end else if (n_chunks == 0 || n_chunks > N_CHUNKS
                || dst_addr[5:0] != 0 || dst_stride[5:0] != 0
                || 64'(dst_stride) < 64'(n_chunks) * 64 || end_byte > 65'h0ffffffffffffffff) begin
                validate = `VX_CMU_ERR_ARGUMENT;
            end
        end
    endfunction
    wire [31:0] head_error = validate(head.opcode, head.slot, head.m, head.acc_addr,
        head.n_chunks, head.dst_addr, head.dst_stride);
    `UNUSED_VAR(active.opcode)

    VX_fifo_queue #(
        .DATAW   ($bits(command_t)),
        .DEPTH   (QUEUE_DEPTH),
        .OUT_REG (1)
    ) command_queue (
        .clk      (clk),
        .reset    (reset),
        .push     (cmd_valid && cmd_ready && !reset),
        .pop      (pop && !reset),
        .data_in  ({cmd_opcode, cmd_core, cmd_tag, cmd_slot, cmd_m, cmd_acc_addr,
                    cmd_accumulate, cmd_n_chunks, cmd_dst_addr, cmd_dst_stride}),
        .data_out (head),
        .empty    (empty),
        .full     (full),
        `UNUSED_PIN (alm_empty),
        `UNUSED_PIN (alm_full),
        `UNUSED_PIN (size)
    );

    assign cmd_ready = !full;
    assign busy = !empty || state != IDLE;
    assign slot_acquire_valid = state == ACQUIRE;
    assign slot_acquire_id = active.slot[0];
    assign slot_acquire_m = active.m;
    assign slot_release_valid = state == COMPUTE && all_finished;
    assign slot_release_id = active.slot[0];
    assign block_valid = state == COMPUTE && issued < INDEX_W'(BLOCKS);
    assign block_a_addr = active.slot * (2 * BANK_ROWS) + kb;
    assign block_a_stride = K_CHUNKS;
    assign block_b_addr = active.slot * (2 * BANK_ROWS) + BANK_ROWS + kb * DIM * N_CHUNKS + nb;
    assign block_b_stride = N_CHUNKS;
    assign block_acc_addr = active.acc_addr + nb;
    assign block_acc_stride = N_CHUNKS;
    assign block_m = active.m;
    assign block_accumulate = active.accumulate || kb != 0;
    assign block_tag = {generation, 8'(issued)};
    assign store_valid = state == STORE;
    assign store_acc_addr = active.acc_addr;
    assign store_acc_stride = N_CHUNKS;
    assign store_m = active.m;
    assign store_n_chunks = active.n_chunks;
    assign store_dst_addr = active.dst_addr;
    assign store_dst_stride = active.dst_stride;
    assign store_tag = {generation, 8'b0};
    assign completion_valid = state == COMPLETE;
    assign completion_core = active.core;
    assign completion_tag = active.tag;
    assign completion_error = error_code;

    always @(posedge clk) begin
        if (reset) begin
            state <= IDLE;
            active <= '0;
            issued <= 0;
            finished <= '0;
            generation <= 0;
            error_code <= 0;
            protocol_error <= 0;
        end else begin
            if (block_done_valid) begin
                if (valid_block_done) begin
                    finished[DONE_INDEX_W'(block_done_tag[7:0])] <= 1;
                end else begin
                    protocol_error <= 1;
                end
            end
            if (store_done_valid && !valid_store_done) begin
                protocol_error <= 1;
            end
            case (state)
                IDLE: begin
                    if (pop) begin
                        active <= head;
                        error_code <= head_error;
                        issued <= 0;
                        finished <= '0;
                        generation <= generation + 24'd1;
                        if (head_error != `VX_CMU_OK) begin
                            state <= COMPLETE;
                        end else begin
                            state <= (head.opcode == `VX_CMU_OP_COMPUTE) ? ACQUIRE : STORE;
                        end
                    end
                end
                ACQUIRE: begin
                    if (slot_acquire_ready) begin
                        state <= COMPUTE;
                    end
                end
                COMPUTE: begin
                    if (block_valid && block_ready) begin
                        issued <= issued + INDEX_W'(1);
                    end
                    if (all_finished) begin
                        state <= COMPLETE;
                    end
                end
                STORE: begin
                    if (store_ready) begin
                        state <= STORE_WAIT;
                    end
                end
                STORE_WAIT: begin
                    if (store_done_valid && valid_store_done) begin
                        state <= COMPLETE;
                    end
                end
                COMPLETE: begin
                    if (completion_ready) begin
                        state <= IDLE;
                    end
                end
                default: begin state <= IDLE; end
            endcase
        end
    end
endmodule
