`include "VX_define.vh"

module VX_cmu_socket import VX_gpu_pkg::*, VX_dxa_pkg::*; #(
    parameter PORTS = `VX_CFG_SOCKET_SIZE * DCACHE_NUM_REQS,
    parameter PORT_W = `LOG2UP(PORTS),
    parameter CORE_W = `LOG2UP(`VX_CFG_SOCKET_SIZE),
    parameter WORDS = DCACHE_WORD_SIZE / 4,
    parameter WORD_W = `LOG2UP(WORDS)
) (
    input wire clk,
    input wire reset,
    VX_mem_bus_if.slave core_bus_if[PORTS],
    VX_mem_bus_if.master cache_bus_if[PORTS],
    VX_mem_bus_if.slave dxa_bus_if,
    VX_mem_bus_if.master mem_bus_if,
    output wire busy
);
    `STATIC_ASSERT(DXA_LMEM_WORD_SIZE == 32, ("CMU requires 32-byte DXA rows"))
    `STATIC_ASSERT(`VX_CFG_L1_LINE_SIZE == 64, ("CMU requires 64-byte memory lines"))
    `STATIC_ASSERT(`VX_CFG_LMEM_LOG_SIZE <= 16, ("DXA CMU destination overlaps LMEM"))

    wire [PORTS-1:0] mmio_req;
    wire [PORTS-1:0][DCACHE_ADDR_WIDTH-1:0] addresses;
    wire [PORTS-1:0][DCACHE_WORD_SIZE*8-1:0] data;
    wire [PORTS-1:0][DCACHE_WORD_SIZE-1:0] byteen;
    wire [PORTS-1:0][DCACHE_TAG_WIDTH-1:0] tags;
    wire [PORTS-1:0] writes, core_ready;
    reg selected_valid;
    reg [PORT_W-1:0] selected;
    reg [WORD_W-1:0] word_sel;
    reg word_found, word_multiple;
    wire req_ready, rsp_valid, rsp_ready;
    wire [31:0] rsp_data;
    reg [PORT_W-1:0] response_port;
    reg [DCACHE_TAG_WIDTH-1:0] response_tag;
    reg response_write, read_active;
    reg [WORD_W-1:0] read_word;
    reg [11:0] read_base;
    reg [CORE_W-1:0] read_core;
    reg [DCACHE_WORD_SIZE*8-1:0] read_data;
    wire read_last = read_word == WORD_W'(WORDS - 1);
    wire mmio_fire = selected_valid && !read_active && req_ready;
    assign rsp_ready = response_write || !read_last || core_ready[response_port];

    wire sync_valid, sync_ready, sync_done;
    wire [CORE_W-1:0] sync_core;
    reg [CORE_W-1:0] flush_core;
    reg [2:0] flush_state;
    reg [PORTS-1:0][15:0] pending;
    reg reads_pending;
    wire [PORTS-1:0] flush_req_fire, flush_rsp_fire;
    assign sync_ready = flush_state == 0;
    assign sync_done = flush_state == 4;

    always @(*) begin
        selected_valid = 0;
        selected = 0;
        for (integer p = PORTS-1; p >= 0; --p) begin
            if (mmio_req[p]) begin
                selected_valid = 1;
                selected = PORT_W'(p);
            end
        end
        word_sel = 0;
        word_found = 0;
        word_multiple = 0;
        for (integer w = 0; w < WORDS; ++w) begin
            if (|byteen[selected][w*4 +: 4]) begin
                word_multiple = word_multiple || word_found;
                word_found = 1;
                word_sel = WORD_W'(w);
            end
        end
        if (!writes[selected]) begin
            word_sel = 0;
            word_multiple = 0;
        end
        reads_pending = 0;
        for (integer p = 0; p < PORTS; ++p) begin
            if (CORE_W'(p / DCACHE_NUM_REQS) == flush_core) begin
                reads_pending = reads_pending || pending[p] != 0;
            end
        end
    end

    for (genvar p = 0; p < PORTS; ++p) begin : g_port
        wire is_mmio = core_bus_if[p].req_data.addr >= (DCACHE_ADDR_WIDTH'(`VX_CMU_MMIO_BASE / DCACHE_WORD_SIZE))
            && core_bus_if[p].req_data.addr < (DCACHE_ADDR_WIDTH'((32'(`VX_CMU_MMIO_BASE) + 32'(`VX_CMU_MMIO_SIZE)) / DCACHE_WORD_SIZE))
            && !core_bus_if[p].req_data.attr[MEM_ATTR_FLUSH_OFFS];
        wire flushing = flush_state != 0 && flush_core == CORE_W'(p / DCACHE_NUM_REQS);
        wire flushing_port = flushing && (p % DCACHE_NUM_REQS == 0);
        wire mmio_response = rsp_valid && read_active && read_last && !response_write && response_port == PORT_W'(p);
        wire drain_response = flushing_port && flush_state == 3;
        assign mmio_req[p] = core_bus_if[p].req_valid && is_mmio;
        assign addresses[p] = core_bus_if[p].req_data.addr;
        assign data[p] = core_bus_if[p].req_data.data;
        assign byteen[p] = core_bus_if[p].req_data.byteen;
        assign tags[p] = core_bus_if[p].req_data.tag;
        assign writes[p] = core_bus_if[p].req_data.rw;
        assign core_ready[p] = core_bus_if[p].rsp_ready;
        assign cache_bus_if[p].req_valid = flushing
            ? (flushing_port && flush_state == 2)
            : (core_bus_if[p].req_valid && !is_mmio);
        always @(*) begin
            cache_bus_if[p].req_data = core_bus_if[p].req_data;
            if (flushing) begin
                cache_bus_if[p].req_data = '0;
                cache_bus_if[p].req_data.addr = DCACHE_ADDR_WIDTH'(`VX_MEM_USER_BASE_ADDR / DCACHE_WORD_SIZE);
                cache_bus_if[p].req_data.byteen = '1;
                cache_bus_if[p].req_data.attr[MEM_ATTR_FLUSH_OFFS] = 1'b1;
            end
        end
        assign core_bus_if[p].req_ready = is_mmio
            ? (selected_valid && !read_active && selected == PORT_W'(p) && req_ready)
            : (!flushing && cache_bus_if[p].req_ready);
        assign core_bus_if[p].rsp_valid = mmio_response || (!drain_response && cache_bus_if[p].rsp_valid);
        always @(*) begin
            core_bus_if[p].rsp_data = cache_bus_if[p].rsp_data;
            if (mmio_response) begin
                core_bus_if[p].rsp_data.data = read_data;
                core_bus_if[p].rsp_data.data[read_word*32 +: 32] = rsp_data;
                core_bus_if[p].rsp_data.tag = response_tag;
            end
        end
        assign cache_bus_if[p].rsp_ready = drain_response || (!mmio_response && core_bus_if[p].rsp_ready);
        assign flush_req_fire[p] = flushing_port && flush_state == 2 && cache_bus_if[p].req_ready;
        assign flush_rsp_fire[p] = drain_response && cache_bus_if[p].rsp_valid;
        wire load_fire = !flushing && cache_bus_if[p].req_valid && cache_bus_if[p].req_ready
            && !cache_bus_if[p].req_data.rw;
        wire load_done = !drain_response && cache_bus_if[p].rsp_valid && cache_bus_if[p].rsp_ready;
        always @(posedge clk) begin
            if (reset) begin
                pending[p] <= 0;
            end else begin
                case ({load_fire, load_done})
                    2'b10: pending[p] <= pending[p] + 1'b1;
                    2'b01: pending[p] <= pending[p] - 1'b1;
                    default: begin end
                endcase
            end
        end
    end

    VX_cmu_core cmu (
        .clk(clk), .reset(reset),
        .req_valid(read_active ? !rsp_valid : selected_valid), .req_ready(req_ready),
        .req_core(read_active ? read_core : CORE_W'(selected / DCACHE_NUM_REQS)),
        .req_addr(read_active ? (read_base + 12'(read_word) * 12'd4) : 12'((32'(addresses[selected]) << $clog2(DCACHE_WORD_SIZE)) + (32'(word_sel) * 4))),
        .req_write(!read_active && writes[selected]), .req_data(data[selected][word_sel*32 +: 32]),
        .req_byteen(word_multiple ? 4'b0 : byteen[selected][word_sel*4 +: 4]),
        .rsp_valid(rsp_valid), .rsp_ready(rsp_ready), .rsp_data(rsp_data),
        .dxa_valid(dxa_bus_if.req_valid), .dxa_ready(dxa_bus_if.req_ready),
        .dxa_addr(32'(dxa_bus_if.req_data.addr) & 32'h7ff),
        .dxa_data(dxa_bus_if.req_data.data), .dxa_byteen(dxa_bus_if.req_data.byteen),
        .dxa_last(dxa_bus_if.req_data.attr[DXA_LMEM_ATTR_W-1]),
        .sync_valid(sync_valid), .sync_ready(sync_ready), .sync_core(sync_core), .sync_done(sync_done),
        .mem_bus_if(mem_bus_if), .busy(busy)
    );
    assign dxa_bus_if.rsp_valid = 0;
    assign dxa_bus_if.rsp_data = '0;
    `UNUSED_VAR ({dxa_bus_if.rsp_ready, dxa_bus_if.req_data.rw,
        dxa_bus_if.req_data.tag, dxa_bus_if.req_data.attr[DXA_LMEM_ATTR_W-2:0]})

    always @(posedge clk) begin
        if (reset) begin
            response_port <= 0;
            response_tag <= 0;
            response_write <= 0;
            read_active <= 0;
            read_word <= 0;
            read_core <= 0;
            read_base <= 0;
            read_data <= 0;
            flush_state <= 0;
            flush_core <= 0;
        end else begin
            if (mmio_fire) begin
                response_port <= selected;
                response_tag <= tags[selected];
                response_write <= writes[selected];
                if (!writes[selected]) begin
                    read_active <= 1;
                    read_word <= 0;
                    read_core <= CORE_W'(selected / DCACHE_NUM_REQS);
                    read_base <= 12'(addresses[selected] << $clog2(DCACHE_WORD_SIZE));
                end
            end
            if (read_active && rsp_valid && rsp_ready) begin
                read_data[read_word*32 +: 32] <= rsp_data;
                if (read_last) begin
                    read_active <= 0;
                end else begin
                    read_word <= read_word + 1'b1;
                end
            end
            if (sync_valid && sync_ready) begin
                flush_core <= sync_core;
                flush_state <= 1;
            end
            if (flush_state == 1 && !reads_pending) begin
                flush_state <= 2;
            end
            if (|flush_req_fire) begin
                flush_state <= 3;
            end
            if (|flush_rsp_fire) begin
                flush_state <= 4;
            end
            if (flush_state == 4) begin
                flush_state <= 0;
            end
        end
    end
endmodule
