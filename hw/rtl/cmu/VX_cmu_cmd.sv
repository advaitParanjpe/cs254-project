`include "VX_platform.vh"
`include "VX_config.vh"
`include "VX_types.vh"

module VX_cmu_cmd #(
    parameter NUM_CLIENTS = `VX_CFG_CMU_NUM_CLIENTS,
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
    output wire                                busy
);
    localparam [1:0] IDLE = 0, PENDING = 1, RUNNING = 2;
    reg [1:0] state;
    reg [NUM_CLIENTS-1:0][`VX_CMU_DESC_WORDS-1:0][31:0] staging;
    reg [NUM_CLIENTS-1:0][31:0] completed_count;
    reg [NUM_CLIENTS-1:0][31:0] completed_tag;
    reg [NUM_CLIENTS-1:0][31:0] completed_error;
    reg [NUM_CLIENTS-1:0] completed_valid;

    `STATIC_ASSERT(NUM_CLIENTS > 0, ("CMU requires clients"))

    assign req_ready = !rsp_valid;
    assign cmd_valid = (state == PENDING);
    assign done_ready = (state == RUNNING);
    assign busy = (state != IDLE);

    wire descriptor_access = (req_addr >= `VX_CMU_REG_DESC_BASE)
                          && (32'(req_addr) < 32'(`VX_CMU_REG_DESC_BASE) + 4 * `VX_CMU_DESC_WORDS);
    wire [$clog2(`VX_CMU_DESC_WORDS)-1:0] descriptor_index =
        $clog2(`VX_CMU_DESC_WORDS)'((32'(req_addr) - 32'(`VX_CMU_REG_DESC_BASE)) >> 2);

    always @(posedge clk) begin
        if (reset) begin
            state <= IDLE;
            staging <= '0;
            completed_count <= '0;
            completed_tag <= '0;
            completed_error <= '0;
            completed_valid <= '0;
            rsp_valid <= 0;
            rsp_id <= 0;
            rsp_data <= 0;
            rsp_error <= 0;
            cmd_core <= 0;
            cmd_opcode <= 0;
            cmd_words <= '0;
        end else begin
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
            end
            if (req_valid && req_ready) begin
                rsp_valid <= 1;
                rsp_id <= req_id;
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
                        default: rsp_error <= `VX_CMU_ERR_ACCESS;
                    endcase
                end else if (req_addr != `VX_CMU_REG_DOORBELL) begin
                    rsp_error <= `VX_CMU_ERR_ACCESS;
                end else if (req_data < `VX_CMU_OP_LOAD || req_data > `VX_CMU_OP_FENCE) begin
                    rsp_error <= `VX_CMU_ERR_OPCODE;
                end else if (busy) begin
                    rsp_error <= `VX_CMU_ERR_BUSY;
                end else if (req_data == `VX_CMU_OP_FENCE) begin
                    completed_count[req_core] <= completed_count[req_core] + 1;
                    completed_tag[req_core] <= staging[req_core][0];
                    completed_error[req_core] <= `VX_CMU_OK;
                    completed_valid[req_core] <= 1;
                end else begin
                    cmd_core <= req_core;
                    cmd_opcode <= req_data;
                    cmd_words <= staging[req_core];
                    state <= PENDING;
                end
            end
        end
    end
endmodule
