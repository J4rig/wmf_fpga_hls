`timescale 1ns / 1ps
// Minimal AXI4 slave memory model for simulating the wmf_cube_swir50 HLS IP.
// All instances share one byte array (sim_mem_pkg::mem), like the four radiance ports share one DDR buffer.
// Plain always blocks (not always_ff): mem has several writers (each port, $readmemh), which always_ff forbids
// and which crashes the xsim kernel instead of giving an error.
// INCR bursts, any number of outstanding reads/writes, zero added latency, in-order responses.

package sim_mem_pkg;
`include "sim_params.svh"
    logic [7:0] mem [0:`SIM_MEM_BYTES-1];
endpackage

module axi_mem_slave #(
    parameter int DATA_WIDTH = 32,
    parameter int ADDR_WIDTH = 64,
    parameter int ID_WIDTH = 1,
    parameter string NAME = "gmem"
) (
    input  logic                      clk,
    input  logic                      rst_n,
    // write address
    input  logic                      awvalid,
    output logic                      awready,
    input  logic [ADDR_WIDTH-1:0]     awaddr,
    input  logic [7:0]                awlen,
    input  logic [2:0]                awsize,
    // write data
    input  logic                      wvalid,
    output logic                      wready,
    input  logic [DATA_WIDTH-1:0]     wdata,
    input  logic [DATA_WIDTH/8-1:0]   wstrb,
    input  logic                      wlast,
    // write response
    output logic                      bvalid,
    input  logic                      bready,
    output logic [1:0]                bresp,
    output logic [ID_WIDTH-1:0]       bid,
    // read address
    input  logic                      arvalid,
    output logic                      arready,
    input  logic [ADDR_WIDTH-1:0]     araddr,
    input  logic [7:0]                arlen,
    input  logic [2:0]                arsize,
    // read data
    output logic                      rvalid,
    input  logic                      rready,
    output logic [DATA_WIDTH-1:0]     rdata,
    output logic                      rlast,
    output logic [1:0]                rresp,
    output logic [ID_WIDTH-1:0]       rid
);
    import sim_mem_pkg::*;
    localparam int BYTES = DATA_WIDTH / 8;

    typedef struct { longint unsigned addr; int beats; int step; } burst_t;
    burst_t read_queue[$];
    burst_t write_queue[$];
    int pending_b;

    burst_t read_burst;
    int     read_beat;
    bit     read_active;
    burst_t write_burst;
    int     write_beat;
    bit     write_active;

    assign awready = 1'b1;
    assign arready = 1'b1;
    assign bresp   = 2'b00;
    assign rresp   = 2'b00;
    assign bid     = '0;
    assign rid     = '0;

    function automatic logic [DATA_WIDTH-1:0] read_word(longint unsigned addr);
        logic [DATA_WIDTH-1:0] word;
        for (int i = 0; i < BYTES; ++i) begin
            word[8*i +: 8] = (addr + i < `SIM_MEM_BYTES) ? mem[addr + i] : 8'hxx;
        end
        return word;
    endfunction

    // Read channel: one beat per cycle while RREADY.
    always @(posedge clk) begin
        if (!rst_n) begin
            read_queue.delete();
            read_active <= 0;
            rvalid <= 0;
            rlast <= 0;
        end else begin
            if (arvalid && arready) begin
                burst_t b;
                b.addr = araddr;
                b.beats = arlen + 1;
                b.step = 1 << arsize;
                if (araddr + b.beats * b.step > `SIM_MEM_BYTES)
                    $error("%s: read outside memory model at 0x%0h", NAME, araddr);
                read_queue.push_back(b);
            end
            if (!rvalid || rready) begin
                // advance / start a burst
                burst_t current;
                int beat;
                bit active;
                current = read_burst;
                beat = read_beat;
                active = read_active;
                if (rvalid && rready) begin
                    beat = beat + 1;
                    if (beat == current.beats) active = 0;
                end
                if (!active && read_queue.size() > 0) begin
                    current = read_queue.pop_front();
                    beat = 0;
                    active = 1;
                end
                read_burst <= current;
                read_beat <= beat;
                read_active <= active;
                if (active) begin
                    rvalid <= 1;
                    rdata <= read_word(current.addr + beat * current.step);
                    rlast <= (beat == current.beats - 1);
                end else begin
                    rvalid <= 0;
                    rlast <= 0;
                end
            end
        end
    end

    // Write channel: data accepted once its address has arrived; B response after WLAST.
    int write_queue_count;
    assign wready = write_active || (write_queue_count > 0);
    always @(posedge clk) begin
        if (!rst_n) begin
            write_queue.delete();
            write_queue_count <= 0;
            write_active <= 0;
            bvalid <= 0;
            pending_b = 0;
        end else begin
            burst_t current;
            int beat;
            bit active;
            if (awvalid && awready) begin
                burst_t b;
                b.addr = awaddr;
                b.beats = awlen + 1;
                b.step = 1 << awsize;
                if (awaddr + b.beats * b.step > `SIM_MEM_BYTES)
                    $error("%s: write outside memory model at 0x%0h", NAME, awaddr);
                write_queue.push_back(b);
            end
            current = write_burst;
            beat = write_beat;
            active = write_active;
            if (wvalid && wready) begin
                longint unsigned addr;
                if (!active) begin
                    current = write_queue.pop_front();
                    beat = 0;
                    active = 1;
                end
                addr = current.addr + beat * current.step;
                for (int i = 0; i < BYTES; ++i) begin
                    if (wstrb[i] && addr + i < `SIM_MEM_BYTES) mem[addr + i] = wdata[8*i +: 8];
                end
                beat = beat + 1;
                if (wlast || beat == current.beats) begin
                    active = 0;
                    pending_b = pending_b + 1;
                end
            end
            write_burst <= current;
            write_beat <= beat;
            write_active <= active;
            write_queue_count <= write_queue.size();
            if (bvalid && bready) pending_b = pending_b - 1;
            bvalid <= (pending_b > 0);
        end
    end
endmodule
