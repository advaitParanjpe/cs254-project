// CMU C writer: copies part of the accumulator SRAM to global memory
// (cmu_design.md 3.4, store op).
//
// One store op at a time. For C row i = 0..m-1 and chunk j = 0..n_chunks-1 it
// reads accumulator row  acc_addr + i * acc_stride + j  (16 fp32 = 64 B) and
// writes it to byte address  dst_addr + i * dst_stride + 64 * j  as one line
// write on the memory port, rows in order and chunks in order within a row.
// Reads run up to QUEUE_SIZE rows ahead of the memory port, so the port sees
// one write per cycle while it accepts them.
//
// Vortex caches do not answer writes, so a write is done when the port
// accepts it: done_valid/done_tag pulse in the cycle the last write is
// accepted. Accumulator rows may then be reused, but writes may remain buffered
// downstream. Software visibility requires socket and cache synchronization.
//
// The sequencer validates store ops; a malformed one (m or n_chunks out of
// range, dst_addr or dst_stride not 64-byte aligned) sets the sticky
// protocol_error and completes without writing.

`include "VX_define.vh"

module VX_cmu_cwriter import VX_gpu_pkg::*; #(
    parameter DIM        = 16,
    parameter TILE_M     = 128,
    parameter N_CHUNKS   = 4,                  // max chunks per C row (TILE_N / DIM)
    parameter ACC_ROWS   = 512,
    parameter ACC_ROW_W  = `LOG2UP(ACC_ROWS),
    parameter QUEUE_SIZE = 4,                  // rows read ahead of the memory port
    parameter MEM_ADDR_W = `VX_CFG_MEM_ADDR_WIDTH - `CLOG2(DIM * 4)    // line address
) (
    input  wire                 clk,
    input  wire                 reset,

    // store op (sequencer)
    input  wire                 store_valid,
    output wire                 store_ready,
    input  wire [31:0]          store_acc_addr,
    input  wire [31:0]          store_acc_stride,
    input  wire [31:0]          store_m,
    input  wire [31:0]          store_n_chunks,
    input  wire [63:0]          store_dst_addr,
    input  wire [31:0]          store_dst_stride,
    input  wire [31:0]          store_tag,
    output wire                 store_done_valid,
    output wire [31:0]          store_done_tag,

    // accumulator read port (VX_cmu_datapath)
    output wire                 acc_rd_valid,
    input  wire                 acc_rd_ready,
    output wire [ACC_ROW_W-1:0] acc_rd_row,
    input  wire [DIM*32-1:0]    acc_rd_data,

    // memory (one input of the socket's L2-facing arbiter)
    VX_mem_bus_if.master        mem_bus_if,

    output wire                 busy,
    output reg                  protocol_error
);
    localparam LINE_BYTES = DIM * 4;
    localparam LINE_SHIFT = `CLOG2(LINE_BYTES);
    localparam M_W   = `CLOG2(TILE_M + 1);
    localparam J_W   = `CLOG2(N_CHUNKS + 1);
    localparam CNT_W = `CLOG2(QUEUE_SIZE + 1);
    localparam QDATAW = MEM_ADDR_W + DIM * 32;

    `STATIC_ASSERT(`IS_POW2(LINE_BYTES), ("C row must be a power-of-two number of bytes"))
    `STATIC_ASSERT(QUEUE_SIZE >= 2, ("C writer needs at least two rows of read-ahead"))

    // ---------------------------------------------------------------------
    // Store op state
    // ---------------------------------------------------------------------

    reg                  active;
    reg [M_W-1:0]        m_r;
    reg [J_W-1:0]        n_r;
    reg [ACC_ROW_W-1:0]  acc_stride_r;
    reg [MEM_ADDR_W-1:0] dst_stride_r;     // in lines
    reg [31:0]           tag_r;

    // read side: next accumulator row and destination line to read
    reg [M_W-1:0]        rd_i;
    reg [J_W-1:0]        rd_j;
    reg [ACC_ROW_W-1:0]  rd_row_base, rd_row;
    reg [MEM_ADDR_W-1:0] rd_line_base, rd_line;
    reg                  rd_done;          // all rows of the op read

    // write side
    reg [M_W+J_W-1:0]    wr_left;          // writes still to be accepted

    reg [CNT_W-1:0]      pending;          // rows read and not yet written
    reg                  rd_inflight;      // a read was accepted last cycle
    reg [MEM_ADDR_W-1:0] rd_inflight_line;

    wire op_ok = (store_m != 0) && (store_m <= TILE_M)
              && (store_n_chunks != 0) && (store_n_chunks <= N_CHUNKS)
              && (store_dst_addr[LINE_SHIFT-1:0] == 0) && (store_dst_stride[LINE_SHIFT-1:0] == 0);

    assign store_ready = !active;
    wire accept = store_valid && store_ready;

    assign acc_rd_valid = active && !rd_done && (pending < CNT_W'(QUEUE_SIZE));
    assign acc_rd_row   = rd_row;
    wire rd_fire = acc_rd_valid && acc_rd_ready;

    // ---------------------------------------------------------------------
    // Row queue: line address + data, filled the cycle after each read
    // ---------------------------------------------------------------------

    wire              q_empty;
    wire [QDATAW-1:0] q_data;
    wire              wr_fire = mem_bus_if.req_valid && mem_bus_if.req_ready;

    VX_fifo_queue #(
        .DATAW (QDATAW),
        .DEPTH (QUEUE_SIZE)
    ) row_queue (
        .clk       (clk),
        .reset     (reset),
        .push      (rd_inflight),
        .pop       (wr_fire),
        .data_in   ({rd_inflight_line, acc_rd_data}),
        .data_out  (q_data),
        .empty     (q_empty),
        `UNUSED_PIN (alm_empty),
        `UNUSED_PIN (full),
        `UNUSED_PIN (alm_full),
        `UNUSED_PIN (size)
    );

    assign mem_bus_if.req_valid        = !q_empty;
    assign mem_bus_if.req_data.rw      = 1'b1;
    assign mem_bus_if.req_data.addr    = q_data[DIM*32 +: MEM_ADDR_W];
    assign mem_bus_if.req_data.data    = q_data[DIM*32-1:0];
    assign mem_bus_if.req_data.byteen  = '1;
    assign mem_bus_if.req_data.attr    = '0;
    assign mem_bus_if.req_data.tag     = '0;
    assign mem_bus_if.rsp_ready        = 1'b1;     // writes get no response
    `UNUSED_VAR ({mem_bus_if.rsp_valid, mem_bus_if.rsp_data})

    wire last_write = wr_fire && (wr_left == (M_W+J_W)'(1));
    reg  done_r;   // malformed op: complete without writing
    assign store_done_valid = last_write || done_r;
    assign store_done_tag   = tag_r;
    assign busy = active;

    always @(posedge clk) begin
        if (reset) begin
            active         <= 1'b0;
            pending        <= '0;
            rd_inflight    <= 1'b0;
            done_r         <= 1'b0;
            protocol_error <= 1'b0;
        end else begin
            done_r      <= 1'b0;
            rd_inflight <= rd_fire;
            pending     <= pending + CNT_W'(rd_fire) - CNT_W'(wr_fire);

            if (accept) begin
                tag_r        <= store_tag;
                m_r          <= M_W'(store_m);
                n_r          <= J_W'(store_n_chunks);
                acc_stride_r <= ACC_ROW_W'(store_acc_stride);
                dst_stride_r <= MEM_ADDR_W'(store_dst_stride >> LINE_SHIFT);
                rd_i         <= '0;
                rd_j         <= '0;
                rd_row_base  <= ACC_ROW_W'(store_acc_addr);
                rd_row       <= ACC_ROW_W'(store_acc_addr);
                rd_line_base <= MEM_ADDR_W'(store_dst_addr >> LINE_SHIFT);
                rd_line      <= MEM_ADDR_W'(store_dst_addr >> LINE_SHIFT);
                wr_left      <= (M_W+J_W)'(store_m * store_n_chunks);
                if (op_ok) begin
                    active  <= 1'b1;
                    rd_done <= 1'b0;
                end else begin
                    done_r         <= 1'b1;
                    protocol_error <= 1'b1;
                end
            end

            if (rd_fire) begin
                rd_inflight_line <= rd_line;
                if (rd_j == n_r - J_W'(1)) begin
                    // next C row
                    rd_j         <= '0;
                    rd_i         <= rd_i + M_W'(1);
                    rd_row_base  <= rd_row_base + acc_stride_r;
                    rd_row       <= rd_row_base + acc_stride_r;
                    rd_line_base <= rd_line_base + dst_stride_r;
                    rd_line      <= rd_line_base + dst_stride_r;
                    if (rd_i == m_r - M_W'(1)) begin
                        rd_done <= 1'b1;
                    end
                end else begin
                    rd_j    <= rd_j + J_W'(1);
                    rd_row  <= rd_row + ACC_ROW_W'(1);
                    rd_line <= rd_line + MEM_ADDR_W'(1);
                end
            end

            if (wr_fire) begin
                wr_left <= wr_left - (M_W+J_W)'(1);
                if (last_write) begin
                    active <= 1'b0;
                end
            end
        end
    end

    // Upper address and stride bits beyond the memory's address width and the
    // accumulator's row count wrap; the sequencer has checked the ranges.
    `UNUSED_VAR ({store_acc_addr, store_acc_stride, store_m, store_n_chunks, store_dst_addr, store_dst_stride})

endmodule
