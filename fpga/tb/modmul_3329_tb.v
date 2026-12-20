`timescale 1ns/1ps
module modmul_3329_tb;
    reg clk = 1'b0;
    always #12.5 clk = ~clk;

    reg rst_n = 1'b0;
    reg start = 1'b0;
    reg [11:0] a = 12'd0, b = 12'd0;
    wire done;
    wire [11:0] p;

    modmul_3329 dut (
        .clk(clk), .rst_n(rst_n), .start(start),
        .a(a), .b(b), .done(done), .p(p)
    );

    task check_mul(input [11:0] x, input [11:0] y);
        integer exp_val;
    begin
        exp_val = (x * y) % 3329;
        @(negedge clk);
        a = x; b = y; start = 1'b1;
        @(negedge clk);
        start = 1'b0;
        @(posedge done);
        #1;
        if (p !== exp_val[11:0]) begin
            $display("FAIL %0d * %0d mod 3329: got %0d, exp %0d", x, y, p, exp_val);
            $fatal(1);
        end
    end
    endtask

    initial begin
        repeat (4) @(posedge clk);
        rst_n = 1'b1;

        check_mul(12'd0,    12'd3328);
        check_mul(12'd1,    12'd17);
        check_mul(12'd17,   12'd17);
        check_mul(12'd1664, 12'd1665);
        check_mul(12'd3303, 12'd128);  // 128^-1 * 128 == 1
        check_mul(12'd3328, 12'd3328); // (-1)*(-1) == 1
        check_mul(12'd2456, 12'd1999);

        $display("[PASS] modmul_3329_tb");
        $finish;
    end
endmodule
