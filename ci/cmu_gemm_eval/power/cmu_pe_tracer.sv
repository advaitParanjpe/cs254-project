// Per-cell port trace for gate-level power (cmu_design.md 8.7), bound into
// every VX_cmu_pe of an RTL cmu_gemm build:
//   make ... CONFIGS="<this file>"   and run with +pe_trace_dir=<dir>
// (cmu_trace_run.sh does both)
// Writes <dir>/<instance path>.trc in gen_tb.py's format: one line per rising
// edge with the values just before it, the same point the harness's own port
// trace samples.
module cmu_pe_tracer (
    input wire        clk,
    input wire        reset,
    input wire        in_valid,
    input wire [15:0] in_a,
    input wire [31:0] in_b,
    input wire [15:0] in_d,
    input wire        in_prop,
    input wire        out_valid,
    input wire [15:0] out_a,
    input wire [31:0] out_b,
    input wire        out_prop
);
    integer fd = 0;
    string dir;
    initial begin
        if ($value$plusargs("pe_trace_dir=%s", dir)) begin
            fd = $fopen($sformatf("%s/%m.trc", dir), "w");
            $fwrite(fd, "# in reset in_valid in_a in_b in_d in_prop ; out out_valid out_a@out_valid out_b@out_valid out_prop@out_valid\n");
        end
    end
    always @(posedge clk) begin
        if (fd != 0) begin
            $fwrite(fd, "%h %h %h %h %h %h %h %h %h %h\n", reset, in_valid, in_a, in_b, in_d, in_prop,
                    out_valid, out_a, out_b, out_prop);
        end
    end
endmodule

bind VX_cmu_pe cmu_pe_tracer tr (
    .clk, .reset, .in_valid, .in_a, .in_b, .in_d, .in_prop,
    .out_valid, .out_a, .out_b, .out_prop
);
