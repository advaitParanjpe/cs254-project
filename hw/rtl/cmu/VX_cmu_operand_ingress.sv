`include "VX_platform.vh"
`include "VX_config.vh"

module VX_cmu_operand_ingress #(
    parameter TILE_M    = `VX_CFG_CMU_TILE_M,
    parameter TILE_N    = `VX_CFG_CMU_TILE_N,
    parameter TILE_K    = `VX_CFG_CMU_TILE_K,
    parameter SPAD_SIZE = `VX_CFG_CMU_SPAD_SIZE,
    localparam ADDR_W   = `CLOG2(SPAD_SIZE / 32)
) (
    input  wire              clk,
    input  wire              reset,
    input  wire              fill_valid,
    output wire              fill_ready,
    input  wire              fill_slot,
    input  wire [31:0]       fill_m,
    input  wire              dxa_valid,
    output wire              dxa_ready,
    input  wire [31:0]       dxa_addr,
    input  wire [255:0]      dxa_data,
    input  wire [31:0]       dxa_byteen,
    input  wire              dxa_last,
    output wire              wr_valid,
    input  wire              wr_ready,
    output wire [ADDR_W-1:0] wr_addr,
    output wire [255:0]      wr_data,
    output wire [31:0]       wr_byteen,
    input  wire              acquire_valid,
    output wire              acquire_ready,
    input  wire              acquire_slot,
    input  wire [31:0]       acquire_m,
    input  wire              release_valid,
    input  wire              release_slot,
    output wire [1:0]        slot_landed,
    output wire [1:0]        slot_busy,
    output reg               protocol_error
);
    localparam BANK_ROWS = SPAD_SIZE / 128;
    localparam BANK_W = `CLOG2(BANK_ROWS);
    `STATIC_ASSERT(`VX_CFG_CMU_DIM == 16 && `VX_CFG_CMU_SPAD_BANKS == 4, ("CMU ingress requires 32-byte rows and four banks"))
    `STATIC_ASSERT(TILE_M > 0 && TILE_M <= 65535 && TILE_N > 0 && TILE_K > 0, ("invalid CMU ingress tile"))
    `STATIC_ASSERT(TILE_N % 16 == 0 && TILE_K % 16 == 0, ("CMU ingress requires full K/N chunks"))
    `STATIC_ASSERT(SPAD_SIZE > 128 && SPAD_SIZE % 128 == 0 && `IS_POW2(BANK_ROWS), ("invalid CMU ingress banks"))
    `STATIC_ASSERT(TILE_M * (TILE_K / 16) <= BANK_ROWS && TILE_K * (TILE_N / 16) <= BANK_ROWS, ("CMU ingress operands exceed banks"))

    reg [1:0] filling, locked, failed;
    reg [1:0][1:0] landed;
    reg [1:0][31:0] rows;
    reg [1:0][1:0][31:0] received;
    wire address_ok = dxa_addr < SPAD_SIZE / 32;
    wire write_slot = dxa_addr[BANK_W+1];
    wire operand_b = dxa_addr[BANK_W];
    wire [31:0] local_row = 32'(dxa_addr[BANK_W-1:0]);
    wire [31:0] expected_bytes = operand_b ? TILE_K * TILE_N * 2 : rows[write_slot] * TILE_K * 2;
    wire [31:0] next_bytes = received[write_slot][operand_b] + 32'($countones(dxa_byteen));
    wire eligible = filling[write_slot] && !failed[write_slot] && !locked[write_slot];
    wire bad_beat = !address_ok || (eligible && (landed[write_slot][operand_b]
        || dxa_byteen == 0 || local_row >= expected_bytes / 32
        || next_bytes > expected_bytes || dxa_last != (next_bytes == expected_bytes)));
    wire write_fire = wr_valid && wr_ready;

    assign fill_ready = !filling[fill_slot] && !locked[fill_slot] && !failed[fill_slot];
    assign dxa_ready = bad_beat || (eligible && wr_ready);
    assign wr_valid = dxa_valid && eligible && !bad_beat;
    assign wr_addr = ADDR_W'(dxa_addr);
    assign wr_data = dxa_data;
    assign wr_byteen = dxa_byteen;
    assign slot_landed[0] = (&landed[0]) && !failed[0];
    assign slot_landed[1] = (&landed[1]) && !failed[1];
    assign slot_busy = locked;
    assign acquire_ready = slot_landed[acquire_slot] && filling[acquire_slot]
        && !locked[acquire_slot] && acquire_m != 0 && acquire_m <= rows[acquire_slot];

    always @(posedge clk) begin
        if (reset) begin
            filling <= 0;
            locked <= 0;
            failed <= 0;
            landed <= 0;
            rows <= 0;
            received <= 0;
            protocol_error <= 0;
        end else begin
            if (fill_valid && fill_ready) begin
                if (fill_m == 0 || fill_m > TILE_M) begin
                    failed[fill_slot] <= 1;
                    protocol_error <= 1;
                end else begin
                    filling[fill_slot] <= 1;
                    rows[fill_slot] <= fill_m;
                    landed[fill_slot] <= 0;
                    received[fill_slot] <= 0;
                end
            end
            if (dxa_valid && bad_beat) begin
                protocol_error <= 1;
                if (address_ok) begin
                    failed[write_slot] <= 1;
                end
            end
            if (write_fire) begin
                received[write_slot][operand_b] <= next_bytes;
                if (dxa_last) begin
                    landed[write_slot][operand_b] <= 1;
                end
            end
            if (acquire_valid && acquire_ready) begin
                filling[acquire_slot] <= 0;
                locked[acquire_slot] <= 1;
            end
            if (acquire_valid && slot_landed[acquire_slot]
                && (acquire_m == 0 || acquire_m > rows[acquire_slot])) begin
                protocol_error <= 1;
            end
            if (release_valid) begin
                if (locked[release_slot]) begin
                    locked[release_slot] <= 0;
                    landed[release_slot] <= 0;
                end else begin
                    protocol_error <= 1;
                end
            end
        end
    end
endmodule
