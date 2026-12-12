`include "VX_platform.vh"

module VX_issue_arbiter_top (
    input wire clk,
    input wire reset,
    input wire [15:0] requests,
    input wire ready,
    output wire [5:0][15:0] grants
);
    for (genvar i = 0; i < 6; ++i) begin : g_width
        localparam N = (i == 0) ? 1 : (i == 1) ? 2 : (i == 2) ? 4
                     : (i == 3) ? 8 : (i == 4) ? 9 : 16;
        wire [N-1:0] onehot;
        wire valid_unused;
        wire [`LOG2UP(N)-1:0] index_unused;
        VX_generic_arbiter #(
            .NUM_REQS (N),
            .TYPE ((N > 8) ? "M" : "R"),
            .STICKY (1)
        ) arb (
            .clk (clk),
            .reset (reset),
            .requests (requests[N-1:0]),
            .grant_ready (ready),
            .grant_onehot (onehot),
            .grant_valid (valid_unused),
            .grant_index (index_unused)
        );
        assign grants[i] = 16'(onehot);
    end
endmodule
