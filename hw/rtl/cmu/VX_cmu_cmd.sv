`include "VX_platform.vh"
`include "VX_config.vh"
`include "VX_types.vh"

module VX_cmu_cmd #(
    parameter NUM_CLIENTS = `VX_CFG_CMU_NUM_CLIENTS,
    parameter QUEUE_DEPTH = `VX_CFG_CMU_CMD_QUEUE_DEPTH,
    parameter CORE_BITS   = (NUM_CLIENTS > 1) ? $clog2(NUM_CLIENTS) : 1
) (
    input  wire                                clk,
    input  wire                                reset,
    input  wire                                req_valid,
    output wire                                req_ready,
    input  wire [CORE_BITS-1:0]                 req_core,
    input  wire [31:0]                          req_id,
    input  wire [11:0]                          req_addr,
    input  wire                                req_write,
    input  wire [31:0]                          req_data,
    input  wire [3:0]                           req_byteen,
    output reg                                 rsp_valid,
    input  wire                                rsp_ready,
    output reg  [31:0]                          rsp_id,
    output reg  [31:0]                          rsp_data,
    output reg  [31:0]                          rsp_error,
    output wire                                cmd_valid,
    input  wire                                cmd_ready,
    output reg  [CORE_BITS-1:0]                 cmd_core,
    output reg  [31:0]                          cmd_opcode,
    output reg  [`VX_CMU_DESC_WORDS-1:0][31:0] cmd_words,
    input  wire                                done_valid,
    output wire                                done_ready,
    input  wire [31:0]                          done_error,
    input  wire [31:0]                          slot_status,
    input  wire                                protocol_error,
    output wire                                prefetch_valid,
    input  wire                                prefetch_ready,
    output wire                                prefetch_slot,
    output wire [31:0]                          prefetch_m,
    output wire                                busy
);
    localparam [1:0] IDLE = 0, PENDING = 1, RUNNING = 2;
    reg [CORE_BITS-1:0] response_core;
    reg [1:0] state;
    localparam PTR_W = $clog2(QUEUE_DEPTH);
    typedef struct packed {
        logic [CORE_BITS-1:0] core;
        logic [31:0] opcode;
        logic [`VX_CMU_DESC_WORDS-1:0][31:0] words;
    } command_t;
    command_t queue_mem [QUEUE_DEPTH];
    reg [PTR_W-1:0] rd_ptr, wr_ptr;
    reg [PTR_W:0] count;
    wire full = count == (PTR_W+1)'(QUEUE_DEPTH);
    wire pop = count != 0 && state == IDLE;
    wire valid_doorbell = req_write && req_addr == `VX_CMU_REG_DOORBELL
        && req_byteen == 4'hf && 32'(req_core) < NUM_CLIENTS
        && req_data >= `VX_CMU_OP_LOAD && req_data <= (`VX_CFG_CMU_EPILOGUE_ENABLED != 0 ? `VX_CMU_OP_EPILOGUE : `VX_CMU_OP_FENCE);
    wire push = req_valid && req_ready && valid_doorbell;
    reg [NUM_CLIENTS-1:0][31:0] submitted_count, sticky_error;
    reg [NUM_CLIENTS-1:0][`VX_CMU_DESC_WORDS-1:0][31:0] staging;
    reg [NUM_CLIENTS-1:0][31:0] completed_count;
    reg [NUM_CLIENTS-1:0][31:0] wait_count;
    reg [NUM_CLIENTS-1:0][31:0] completed_tag;
    reg [NUM_CLIENTS-1:0][31:0] completed_error;
    reg [NUM_CLIENTS-1:0] completed_valid;

    `STATIC_ASSERT(NUM_CLIENTS > 0, ("CMU requires clients"))

    `STATIC_ASSERT(QUEUE_DEPTH >= 2 && (QUEUE_DEPTH & (QUEUE_DEPTH - 1)) == 0, ("CMU queue depth must be a power of two"))
    wire wait_pending = !req_write && req_addr == `VX_CMU_REG_WAIT_COUNT
        && 32'(req_core) < NUM_CLIENTS
        && $signed(completed_count[req_core] - wait_count[req_core]) < 0
        && sticky_error[req_core] == 0 && !protocol_error;
    wire prefetch_access = req_write && req_addr == `VX_CMU_REG_PREFETCH;
    wire valid_prefetch = prefetch_access && `VX_CFG_CMU_PREFETCH_ENABLED != 0
        && req_byteen == 4'hf && 32'(req_core) < NUM_CLIENTS
        && req_data[31:17] == 0 && req_data[15:0] != 0
        && 32'(req_data[15:0]) <= `VX_CFG_CMU_TILE_M;
    assign prefetch_valid = req_valid && !rsp_valid && valid_prefetch;
    assign prefetch_slot = req_data[16];
    assign prefetch_m = {16'b0, req_data[15:0]};
    assign req_ready = !rsp_valid && !(valid_doorbell && full) && !wait_pending
        && (!valid_prefetch || prefetch_ready);
    assign cmd_valid = (state == PENDING);
    assign done_ready = (state == RUNNING);
    assign busy = (state != IDLE) || (count != 0);

    wire descriptor_access = (req_addr >= `VX_CMU_REG_DESC_BASE)
                          && (32'(req_addr) < 32'(`VX_CMU_REG_DESC_BASE) + 4 * `VX_CMU_DESC_WORDS);
    wire [$clog2(`VX_CMU_DESC_WORDS)-1:0] descriptor_index =
        $clog2(`VX_CMU_DESC_WORDS)'((32'(req_addr) - 32'(`VX_CMU_REG_DESC_BASE)) >> 2);

    always @(posedge clk) begin
        if (reset) begin
            state <= IDLE;
            rd_ptr <= 0;
            wr_ptr <= 0;
            count <= 0;
            submitted_count <= '0;
            sticky_error <= '0;
            staging <= '0;
            completed_count <= '0;
            wait_count <= '0;
            completed_tag <= '0;
            completed_error <= '0;
            completed_valid <= '0;
            rsp_valid <= 0;
            rsp_id <= 0;
            response_core <= 0;
            rsp_data <= 0;
            rsp_error <= 0;
            cmd_core <= 0;
            cmd_opcode <= 0;
            cmd_words <= '0;
        end else begin
            case ({push, pop})
                2'b10: count <= count + 1'b1;
                2'b01: count <= count - 1'b1;
                default: begin end
            endcase
            if (push) begin
                queue_mem[wr_ptr] <= {req_core, req_data, staging[req_core]};
                wr_ptr <= wr_ptr + 1'b1;
                submitted_count[req_core] <= submitted_count[req_core] + 1;
            end
            if (pop) begin
                {cmd_core, cmd_opcode, cmd_words} <= queue_mem[rd_ptr];
                rd_ptr <= rd_ptr + 1'b1;
                state <= PENDING;
            end
            if (rsp_valid && rsp_ready) begin
                rsp_valid <= 0;
            end
            if (cmd_valid && cmd_ready) begin
                state <= RUNNING;
            end
            if (done_valid && done_ready) begin
                state <= IDLE;
                completed_count[cmd_core] <= completed_count[cmd_core] + 1;
                completed_tag[cmd_core] <= cmd_words[0];
                completed_error[cmd_core] <= done_error;
                completed_valid[cmd_core] <= 1;
                if (done_error != 0 && sticky_error[cmd_core] == 0) begin
                    sticky_error[cmd_core] <= done_error;
                end
            end
            if (req_valid && req_ready) begin
                rsp_valid <= 1;
                rsp_id <= req_id;
                response_core <= req_core;
                rsp_data <= 0;
                rsp_error <= `VX_CMU_OK;
                if (32'(req_core) >= NUM_CLIENTS || req_addr[1:0] != 0
                    || (req_write && req_byteen != 4'hf)) begin
                    rsp_error <= `VX_CMU_ERR_ACCESS;
                end else if (descriptor_access) begin
                    if (req_write) begin
                        staging[req_core][descriptor_index] <= req_data;
                    end else begin
                        rsp_data <= staging[req_core][descriptor_index];
                    end
                end else if (!req_write) begin
                    case (req_addr)
                        `VX_CMU_REG_VERSION: rsp_data <= `VX_CMU_ABI_VERSION;
                        `VX_CMU_REG_STATUS: rsp_data <= {30'b0, completed_valid[req_core], busy};
                        `VX_CMU_REG_DONE_COUNT: rsp_data <= completed_count[req_core];
                        `VX_CMU_REG_DONE_TAG: rsp_data <= completed_tag[req_core];
                        `VX_CMU_REG_DONE_ERROR: rsp_data <= completed_error[req_core];
                        `VX_CMU_REG_SUBMIT_COUNT: rsp_data <= submitted_count[req_core];
                        `VX_CMU_REG_SLOT_STATUS: rsp_data <= slot_status;
                        `VX_CMU_REG_PREFETCH,
                        `VX_CMU_REG_ERROR: rsp_data <= protocol_error ? `VX_CMU_ERR_PROTOCOL : sticky_error[req_core];
                        `VX_CMU_REG_WAIT_COUNT: rsp_data <= protocol_error ? `VX_CMU_ERR_PROTOCOL : sticky_error[req_core];
                        default: rsp_data <= 0;
                    endcase
                end else if (prefetch_access) begin
                    if (!valid_prefetch) begin
                        rsp_error <= `VX_CMU_ERR_ARGUMENT;
                    end
                end else if (req_addr == `VX_CMU_REG_WAIT_COUNT) begin
                    wait_count[req_core] <= req_data;
                end else if (req_addr == `VX_CMU_REG_ERROR && req_data == 0) begin
                    sticky_error[req_core] <= 0;
                end else if (req_addr != `VX_CMU_REG_DOORBELL) begin
                    rsp_error <= `VX_CMU_ERR_ACCESS;
                end else if (req_data < `VX_CMU_OP_LOAD || req_data > (`VX_CFG_CMU_EPILOGUE_ENABLED != 0 ? `VX_CMU_OP_EPILOGUE : `VX_CMU_OP_FENCE)) begin
                    rsp_error <= `VX_CMU_ERR_OPCODE;
                end
            end
            // Posted stores have no response at the LSU; preserve access failures.
            if (rsp_valid && rsp_error != 0 && 32'(response_core) < NUM_CLIENTS
                && sticky_error[response_core] == 0) begin
                sticky_error[response_core] <= rsp_error;
            end
        end
    end
endmodule
