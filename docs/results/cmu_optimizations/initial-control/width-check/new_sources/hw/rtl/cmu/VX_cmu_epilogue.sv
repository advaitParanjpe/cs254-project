`include "VX_platform.vh"
`include "VX_config.vh"

module VX_cmu_epilogue #(
    parameter ADDR_W = `VX_CFG_MEM_ADDR_WIDTH - 6
) (
    input wire clk,
    input wire reset,
    input wire cmd_valid,
    output wire cmd_ready,
    input wire cmd_slot,
    input wire [31:0] cmd_m,
    input wire [31:0] cmd_acc,
    input wire [63:0] cmd_dst,
    input wire [31:0] cmd_stride,
    input wire [31:0] cmd_tag,
    output wire done_valid,
    input wire done_ready,
    output wire [31:0] done_tag,
    output wire busy,
    output wire acc_valid,
    input wire acc_ready,
    output wire [8:0] acc_row,
    input wire [511:0] acc_data,
    output wire operand_valid,
    input wire operand_ready,
    output wire [31:0] operand_addr,
    output wire [255:0] operand_data,
    output wire operand_last,
    output wire mem_valid,
    input wire mem_ready,
    output wire [ADDR_W-1:0] mem_addr,
    output wire [511:0] mem_data
);
    typedef enum logic [2:0] {IDLE, READ, CAPTURE, OPERAND, MEMORY, DONE} state_t;
    state_t state;
    reg slot;
    reg [31:0] rows, index, base, tag;
    reg [ADDR_W-1:0] dst, stride;
    reg [255:0] beat;
    reg [511:0] line;
    function automatic [15:0] relu_half(input [31:0] bits);
        reg [31:0] mag, rounded, mantissa, shift;
        begin
            mag = bits & 32'h7fffffff;
            rounded = 0;
            mantissa = (mag & 32'h7fffff) | 32'h800000;
            shift = 126 - (mag >> 23);
            if (bits[31] || mag > 32'h7f800000 || mag < 32'h33000000) begin
                relu_half = 0;
            end else if (mag >= 32'h38800000 && mag < 32'h47800000) begin
                rounded = mag + 32'hfff + ((mag >> 13) & 1) - 32'h38000000;
                relu_half = 16'(rounded >> 13);
            end else if (mag < 32'h38800000) begin
                rounded = mantissa + ((32'd1 << (shift - 1)) - 1)
                        + ((mantissa >> shift) & 1);
                relu_half = 16'(rounded >> shift);
            end else begin
                relu_half = 16'h7c00;
            end
        end
    endfunction
    assign cmd_ready = state == IDLE;
    assign busy = state != IDLE;
    assign done_valid = state == DONE;
    assign done_tag = tag;
    assign acc_valid = state == READ;
    assign acc_row = 9'(base + index);
    assign operand_valid = state == OPERAND;
    assign operand_addr = 32'(slot) * (`VX_CFG_CMU_SPAD_SIZE / 64) + index;
    assign operand_data = beat;
    assign operand_last = index == rows - 1;
    assign mem_valid = state == MEMORY;
    wire [31:0] row_offset = index >> 2;
    wire [31:0] half_offset = (index >> 1) & 1;
    assign mem_addr = dst + ADDR_W'(row_offset) * stride + ADDR_W'(half_offset);
    assign mem_data = line;
    always @(posedge clk) begin
        if (reset) begin
            state <= IDLE;
            slot <= 0;
            rows <= 0;
            index <= 0;
            base <= 0;
            tag <= 0;
            dst <= 0;
            stride <= 0;
            beat <= 0;
            line <= 0;
        end else begin
            case (state)
                IDLE: begin
                    if (cmd_valid) begin
                        slot <= cmd_slot;
                        rows <= cmd_m * 4;
                        index <= 0;
                        base <= cmd_acc;
                        tag <= cmd_tag;
                        dst <= ADDR_W'(cmd_dst >> 6);
                        stride <= ADDR_W'(cmd_stride >> 6);
                        state <= READ;
                    end
                end
                READ: begin
                    if (acc_ready) begin
                        state <= CAPTURE;
                    end
                end
                CAPTURE: begin
                    for (integer lane = 0; lane < 16; ++lane) begin
                        beat[lane*16 +: 16] <= relu_half(acc_data[lane*32 +: 32]);
                        line[32'(index[0])*256 + lane*16 +: 16] <= relu_half(acc_data[lane*32 +: 32]);
                    end
                    state <= OPERAND;
                end
                OPERAND: begin
                    if (operand_ready) begin
                        if (index[0]) begin
                            state <= MEMORY;
                        end else begin
                            index <= index + 1;
                            state <= READ;
                        end
                    end
                end
                MEMORY: begin
                    if (mem_ready) begin
                        if (index == rows - 1) begin
                            state <= DONE;
                        end else begin
                            index <= index + 1;
                            state <= READ;
                        end
                    end
                end
                DONE: begin
                    if (done_ready) begin
                        state <= IDLE;
                    end
                end
                default: begin state <= IDLE; end
            endcase
        end
    end
endmodule
