`timescale 1ns/1ps
module csd_inv_sqrt2_tb;
    reg clk = 1'b0;
    always #12.5 clk = ~clk; // 40 MHz

    reg rst_n = 1'b0;
    reg in_valid = 1'b0;
    reg signed [17:0] v_in = 18'sd0;
    wire out_valid;
    wire signed [15:0] v_out;
    wire overflow;

    csd_inv_sqrt2 dut (
        .clk(clk), .rst_n(rst_n),
        .in_valid(in_valid), .v_in(v_in),
        .out_valid(out_valid), .v_out(v_out), .overflow(overflow)
    );

    task check_vec(input signed [17:0] x, input signed [15:0] exp_y, input exp_ovf);
    begin
        @(negedge clk);
        v_in = x;
        in_valid = 1'b1;
        @(negedge clk);
        in_valid = 1'b0;
        @(posedge out_valid);
        #1;
        if (v_out !== exp_y || overflow !== exp_ovf) begin
            $display("FAIL x=%0d: got y=%0d ovf=%0b, exp y=%0d ovf=%0b",
                     x, v_out, overflow, exp_y, exp_ovf);
            $fatal(1);
        end
    end
    endtask

    initial begin
        repeat (4) @(posedge clk);
        rst_n = 1'b1;

        check_vec(18'sd0,      16'sd0,      1'b0);
        check_vec(18'sd16384,  16'sd11585,  1'b0); // +1.0 -> +1/sqrt(2)
        check_vec(-18'sd16384, -16'sd11585, 1'b0); // -1.0 -> -1/sqrt(2)
        check_vec(18'sd23170,  16'sd16383,  1'b0); // 2*11585*11585/2^14 = 16383.33 -> 16383 (bit-exact)
        check_vec(18'sd32768,  16'sd23170,  1'b0); // +2.0 (Q3.14) -> +sqrt(2) without wrap
        // +4.0 overflows Q2.14: verify overflow flag latches cleanly
        @(negedge clk); v_in = 18'sd65536; in_valid = 1'b1;
        @(negedge clk); in_valid = 1'b0;
        @(posedge out_valid); #1;
        if (overflow !== 1'b1) begin $display("FAIL expected overflow=1 for x=65536"); $fatal(1); end

        $display("[PASS] csd_inv_sqrt2_tb");
        $finish;
    end
endmodule
