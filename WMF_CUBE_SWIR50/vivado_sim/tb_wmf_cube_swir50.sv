// Vivado (xsim) testbench for the wmf_cube_swir50 HLS IP (RTL from Vitis HLS synthesis).
// Loads mem_init.hex (radiance cube, target spectrum) into a shared memory model, programs the AXI-Lite
// registers like the host would, runs one wmf_cube_swir50 call over all columns and dumps the scores to
// scores_rtl.hex. Prints the cycle at which each column's last score was written (pipeline interval).
`timescale 1ns / 1ps
`include "sim_params.svh"

module tb_wmf_cube_swir50;
    import sim_mem_pkg::*;

    localparam real CLK_PERIOD = 5.0;   // 200 MHz
    logic clk = 0;
    logic rst_n = 0;
    always #(CLK_PERIOD / 2) clk = ~clk;

    longint unsigned cycle = 0;
    always @(posedge clk) cycle <= cycle + 1;

    // ---------------- AXI-Lite control ----------------
    logic        ctl_awvalid = 0, ctl_awready, ctl_wvalid = 0, ctl_wready;
    logic [6:0]  ctl_awaddr = 0, ctl_araddr = 0;
    logic [31:0] ctl_wdata = 0, ctl_rdata;
    logic [3:0]  ctl_wstrb = 4'hf;
    logic        ctl_bvalid, ctl_bready = 0, ctl_arvalid = 0, ctl_arready, ctl_rvalid, ctl_rready = 0;
    logic [1:0]  ctl_bresp, ctl_rresp;
    logic        interrupt;

    // ---------------- AXI masters gmem0..gmem4 ----------------
`define AXI_WIRES(P, W) \
    logic P``_awvalid, P``_awready, P``_wvalid, P``_wready, P``_wlast, P``_bvalid, P``_bready; \
    logic P``_arvalid, P``_arready, P``_rvalid, P``_rready, P``_rlast; \
    logic [63:0] P``_awaddr, P``_araddr; logic [7:0] P``_awlen, P``_arlen; logic [2:0] P``_awsize, P``_arsize; \
    logic [W-1:0] P``_wdata, P``_rdata; logic [W/8-1:0] P``_wstrb; logic [1:0] P``_bresp, P``_rresp; \
    logic [0:0] P``_bid, P``_rid;
    `AXI_WIRES(gmem0, 64)
    `AXI_WIRES(gmem1, 32)
    `AXI_WIRES(gmem2, 32)
    `AXI_WIRES(gmem3, 32)
    `AXI_WIRES(gmem4, 64)

`define AXI_SLAVE(P, W) \
    axi_mem_slave #(.DATA_WIDTH(W), .NAME(`"P`")) P``_mem ( \
        .clk(clk), .rst_n(rst_n), \
        .awvalid(P``_awvalid), .awready(P``_awready), .awaddr(P``_awaddr), .awlen(P``_awlen), .awsize(P``_awsize), \
        .wvalid(P``_wvalid), .wready(P``_wready), .wdata(P``_wdata), .wstrb(P``_wstrb), .wlast(P``_wlast), \
        .bvalid(P``_bvalid), .bready(P``_bready), .bresp(P``_bresp), .bid(P``_bid), \
        .arvalid(P``_arvalid), .arready(P``_arready), .araddr(P``_araddr), .arlen(P``_arlen), .arsize(P``_arsize), \
        .rvalid(P``_rvalid), .rready(P``_rready), .rdata(P``_rdata), .rlast(P``_rlast), .rresp(P``_rresp), .rid(P``_rid));
    `AXI_SLAVE(gmem0, 64)
    `AXI_SLAVE(gmem1, 32)
    `AXI_SLAVE(gmem2, 32)
    `AXI_SLAVE(gmem3, 32)
    `AXI_SLAVE(gmem4, 64)

`define AXI_PORTS(P) \
    .m_axi_``P``_AWVALID(P``_awvalid), .m_axi_``P``_AWREADY(P``_awready), .m_axi_``P``_AWADDR(P``_awaddr), \
    .m_axi_``P``_AWID(), .m_axi_``P``_AWLEN(P``_awlen), .m_axi_``P``_AWSIZE(P``_awsize), .m_axi_``P``_AWBURST(), \
    .m_axi_``P``_AWLOCK(), .m_axi_``P``_AWCACHE(), .m_axi_``P``_AWPROT(), .m_axi_``P``_AWQOS(), .m_axi_``P``_AWREGION(), \
    .m_axi_``P``_AWUSER(), .m_axi_``P``_WVALID(P``_wvalid), .m_axi_``P``_WREADY(P``_wready), .m_axi_``P``_WDATA(P``_wdata), \
    .m_axi_``P``_WSTRB(P``_wstrb), .m_axi_``P``_WLAST(P``_wlast), .m_axi_``P``_WID(), .m_axi_``P``_WUSER(), \
    .m_axi_``P``_ARVALID(P``_arvalid), .m_axi_``P``_ARREADY(P``_arready), .m_axi_``P``_ARADDR(P``_araddr), \
    .m_axi_``P``_ARID(), .m_axi_``P``_ARLEN(P``_arlen), .m_axi_``P``_ARSIZE(P``_arsize), .m_axi_``P``_ARBURST(), \
    .m_axi_``P``_ARLOCK(), .m_axi_``P``_ARCACHE(), .m_axi_``P``_ARPROT(), .m_axi_``P``_ARQOS(), .m_axi_``P``_ARREGION(), \
    .m_axi_``P``_ARUSER(), .m_axi_``P``_RVALID(P``_rvalid), .m_axi_``P``_RREADY(P``_rready), .m_axi_``P``_RDATA(P``_rdata), \
    .m_axi_``P``_RLAST(P``_rlast), .m_axi_``P``_RID(P``_rid), .m_axi_``P``_RUSER(1'b0), .m_axi_``P``_RRESP(P``_rresp), \
    .m_axi_``P``_BVALID(P``_bvalid), .m_axi_``P``_BREADY(P``_bready), .m_axi_``P``_BRESP(P``_bresp), \
    .m_axi_``P``_BID(P``_bid), .m_axi_``P``_BUSER(1'b0)

    wmf_cube_swir50 dut (
        .ap_clk(clk), .ap_rst_n(rst_n), .interrupt(interrupt),
        .s_axi_control_AWVALID(ctl_awvalid), .s_axi_control_AWREADY(ctl_awready), .s_axi_control_AWADDR(ctl_awaddr),
        .s_axi_control_WVALID(ctl_wvalid), .s_axi_control_WREADY(ctl_wready), .s_axi_control_WDATA(ctl_wdata),
        .s_axi_control_WSTRB(ctl_wstrb), .s_axi_control_ARVALID(ctl_arvalid), .s_axi_control_ARREADY(ctl_arready),
        .s_axi_control_ARADDR(ctl_araddr), .s_axi_control_RVALID(ctl_rvalid), .s_axi_control_RREADY(ctl_rready),
        .s_axi_control_RDATA(ctl_rdata), .s_axi_control_RRESP(ctl_rresp), .s_axi_control_BVALID(ctl_bvalid),
        .s_axi_control_BREADY(ctl_bready), .s_axi_control_BRESP(ctl_bresp),
        `AXI_PORTS(gmem0), `AXI_PORTS(gmem1), `AXI_PORTS(gmem2), `AXI_PORTS(gmem3), `AXI_PORTS(gmem4)
    );

    task automatic ctl_write(input logic [6:0] addr, input logic [31:0] data);
        @(posedge clk);
        ctl_awaddr <= addr; ctl_awvalid <= 1; ctl_wdata <= data; ctl_wvalid <= 1; ctl_bready <= 1;
        fork
            begin do @(posedge clk); while (!ctl_awready); ctl_awvalid <= 0; end
            begin do @(posedge clk); while (!ctl_wready); ctl_wvalid <= 0; end
        join
        do @(posedge clk); while (!ctl_bvalid);
        ctl_bready <= 0;
    endtask

    task automatic ctl_read(input logic [6:0] addr, output logic [31:0] data);
        @(posedge clk);
        ctl_araddr <= addr; ctl_arvalid <= 1; ctl_rready <= 1;
        do @(posedge clk); while (!ctl_arready);
        ctl_arvalid <= 0;
        while (!ctl_rvalid) @(posedge clk);
        data = ctl_rdata;
        @(posedge clk);
        ctl_rready <= 0;
    endtask

    task automatic set_pointer(input logic [6:0] addr, input longint unsigned value);
        ctl_write(addr, value[31:0]);
        ctl_write(addr + 4, value[63:32]);
    endtask

    // ---------------- column completion monitor (scores port) ----------------
    longint unsigned start_cycle = 0;
    longint unsigned column_done_cycle [`SIM_NUM_COLS];
    int column_writes [`SIM_NUM_COLS];
    longint unsigned score_write_addr[$];
    always @(posedge clk) begin
        if (gmem4_awvalid && gmem4_awready) begin
            for (int beat = 0; beat <= gmem4_awlen; ++beat)
                score_write_addr.push_back(gmem4_awaddr + 8 * beat);
        end
        if (gmem4_wvalid && gmem4_wready && score_write_addr.size() > 0) begin
            automatic longint unsigned addr = score_write_addr.pop_front();
            automatic int column = ((addr - `SIM_SCORES_BASE) / 8) % `SIM_NUM_COLS;
            column_writes[column]++;
            if (column_writes[column] == `SIM_ROWS) begin
                column_done_cycle[column] = cycle - start_cycle;
                $display("[%0t] column %0d finished at cycle %0d", $time, column, cycle - start_cycle);
            end
        end
    end

    // progress
    always @(posedge clk) begin
        if (start_cycle != 0 && (cycle - start_cycle) % 250000 == 0 && cycle != start_cycle)
            $display("[%0t] progress: %0d cycles", $time, cycle - start_cycle);
    end

    initial begin
        logic [31:0] status;
        int fd;
        foreach (column_writes[i]) column_writes[i] = 0;
        $display("Loading memory image (%0d bytes)...", `SIM_MEM_BYTES);
        // $readmemh into this shared array crashes the xsim 2025.2 kernel at start-up; load with $fscanf.
        begin
            int fd_in, value, n;
            fd_in = $fopen("mem_init.hex", "r");
            if (fd_in == 0) $fatal(1, "cannot open mem_init.hex");
            for (int i = 0; i < `SIM_MEM_BYTES; ++i) begin
                n = $fscanf(fd_in, "%h", value);
                if (n != 1) $fatal(1, "mem_init.hex ends at byte %0d", i);
                mem[i] = value[7:0];
            end
            $fclose(fd_in);
        end
        repeat (20) @(posedge clk);
        rst_n <= 1;
        repeat (20) @(posedge clk);

        set_pointer(7'h10, `SIM_RADIANCE_BASE);   // radiance_mean
        set_pointer(7'h1c, `SIM_RADIANCE_BASE);   // radiance_amax
        set_pointer(7'h28, `SIM_RADIANCE_BASE);   // radiance_cov
        set_pointer(7'h34, `SIM_RADIANCE_BASE);   // radiance_score
        set_pointer(7'h40, `SIM_SPECTRUM_BASE);   // target_spectrum
        set_pointer(7'h4c, `SIM_SCORES_BASE);     // scores
        ctl_write(7'h58, `SIM_NUM_COLS);          // num_cols
        ctl_write(7'h04, 32'h1);                  // global interrupt enable
        ctl_write(7'h08, 32'h1);                  // ap_done interrupt
        $display("Starting wmf_cube_swir50: %0d columns", `SIM_NUM_COLS);
        start_cycle = cycle;
        ctl_write(7'h00, 32'h1);                  // ap_start

        wait (interrupt === 1'b1);
        $display("ap_done after %0d cycles (%.3f ms at 200 MHz)", cycle - start_cycle,
                 (cycle - start_cycle) * CLK_PERIOD * 1e-6);
        ctl_read(7'h00, status);
        $display("control register: 0x%08h", status);
        for (int c = 1; c < `SIM_NUM_COLS; ++c)
            $display("interval column %0d -> %0d: %0d cycles", c - 1, c,
                     column_done_cycle[c] - column_done_cycle[c - 1]);

        fd = $fopen("scores_rtl.hex", "w");
        for (int i = 0; i < `SIM_ROWS * `SIM_NUM_COLS; ++i) begin
            logic [63:0] word;
            for (int b = 0; b < 8; ++b) word[8*b +: 8] = mem[`SIM_SCORES_BASE + 8 * i + b];
            $fdisplay(fd, "%016h", word);
        end
        $fclose(fd);
        $display("Wrote scores_rtl.hex");
        $finish;
    end

    // Generous timeout: 3 M cycles per column + 5 M.
    initial begin
        #((5000000.0 + 3000000.0 * `SIM_NUM_COLS) * CLK_PERIOD);
        $display("TIMEOUT");
        $finish;
    end
endmodule
