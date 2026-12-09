`include "VX_platform.vh"
`include "VX_config.vh"

module VX_cmu_write_window #(
    parameter WINDOW = `VX_CFG_CMU_WRITE_WINDOW,
    parameter ADDR_W = 26
) (
    input wire clk,
    input wire reset,
    input wire write_valid,
    output wire write_ready,
    input wire [ADDR_W-1:0] write_addr,
    output wire req_valid,
    input wire req_ready,
    output wire req_write,
    output wire [ADDR_W-1:0] req_addr,
    input wire rsp_valid,
    output wire rsp_ready,
    output wire empty
);
    localparam COUNT_W = $clog2(WINDOW + 1);
    reg read_pending;
    reg [ADDR_W-1:0] read_addr;
    reg [COUNT_W-1:0] outstanding;
    wire capacity = outstanding < COUNT_W'(WINDOW);
    wire read_fire = req_valid && req_ready && !req_write;
    wire rsp_fire = rsp_valid && rsp_ready;

    `STATIC_ASSERT(WINDOW >= 1, ("CMU write window must be positive"))
    assign write_ready = !read_pending && capacity && req_ready;
    assign req_valid = read_pending || (capacity && write_valid);
    assign req_write = !read_pending;
    assign req_addr = read_pending ? read_addr : write_addr;
    assign rsp_ready = outstanding != 0;
    assign empty = !read_pending && outstanding == 0;

    always @(posedge clk) begin
        if (reset) begin
            read_pending <= 0;
            read_addr <= 0;
            outstanding <= 0;
        end else begin
            if (write_valid && write_ready) begin
                read_addr <= write_addr;
                read_pending <= 1;
            end
            if (read_fire) begin
                read_pending <= 0;
            end
            case ({read_fire, rsp_fire})
                2'b10: outstanding <= outstanding + COUNT_W'(1);
                2'b01: outstanding <= outstanding - COUNT_W'(1);
                default: begin end
            endcase
        end
    end
endmodule
