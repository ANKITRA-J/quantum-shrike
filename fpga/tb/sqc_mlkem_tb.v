`timescale 1ns/1ps
module sqc_mlkem_tb;
    wire clk_en;
    reg  spi_sck  = 1'b0;
    reg  spi_cs   = 1'b1;
    reg  spi_mosi = 1'b0;
    wire spi_miso;
    wire led;

    sqc_mlkem_top dut (
        .clk_en(clk_en),
        .spi_sck(spi_sck), .spi_cs(spi_cs),
        .spi_mosi(spi_mosi), .spi_miso(spi_miso),
        .led(led)
    );

    task spi_byte(input [7:0] tx, output [7:0] rx);
        integer b;
    begin
        rx = 8'd0;
        for (b = 7; b >= 0; b = b - 1) begin
            spi_mosi = tx[b];
            #500;
            spi_sck = 1'b1;
            rx[b] = spi_miso;
            #500;
            spi_sck = 1'b0;
        end
    end
    endtask

    function [6:0] bitrev7(input [6:0] x);
        integer j;
    begin
        for (j = 0; j < 7; j = j + 1)
            bitrev7[j] = x[6 - j];
    end
    endfunction

    function [11:0] mod_pow17(input [7:0] exp);
        integer m;
        reg [31:0] res, base;
    begin
        res  = 32'd1;
        base = 32'd17;
        for (m = 0; m < 8; m = m + 1) begin
            if (exp[m]) res = (res * base) % 3329;
            base = (base * base) % 3329;
        end
        mod_pow17 = res[11:0];
    end
    endfunction

    reg [7:0] rx;
    reg [15:0] word;
    integer k;

    initial begin
        #25000;

        // 1. LOAD_TWIDDLES (0x10): 128 zetas + 128 gammas (256 x u16 LE)
        spi_cs = 1'b0; #200;
        spi_byte(8'h10, rx);
        if (rx !== 8'h4A) begin $display("Expected READY 0x4A, got 0x%02x", rx); $fatal(1); end
        for (k = 0; k < 128; k = k + 1) begin
            word = {4'd0, mod_pow17({1'b0, bitrev7(k[6:0])})};
            spi_byte(word[7:0], rx);
            spi_byte(word[15:8], rx);
        end
        for (k = 0; k < 128; k = k + 1) begin
            word = {4'd0, mod_pow17(({1'b0, bitrev7(k[6:0])} << 1) + 8'd1)};
            spi_byte(word[7:0], rx);
            spi_byte(word[15:8], rx);
        end
        #200; spi_cs = 1'b1; #500;

        // 2. LOAD_POLY slot 0 (0x11): poly[i] = (i * 13 + 7) % 3329
        spi_cs = 1'b0; #200;
        spi_byte(8'h11, rx);
        spi_byte(8'd0, rx);
        for (k = 0; k < 256; k = k + 1) begin
            word = (k * 13 + 7) % 3329;
            spi_byte(word[7:0], rx);
            spi_byte(word[15:8], rx);
        end
        #200; spi_cs = 1'b1; #500;

        // 3. RUN_NTT slot 0 (0x14) and poll until ready
        spi_cs = 1'b0; #200;
        spi_byte(8'h14, rx);
        spi_byte(8'd0, rx);
        #200; spi_cs = 1'b1;

        rx = 8'h4B;
        while (rx === 8'h4B) begin
            #20000;
            spi_cs = 1'b0; #200;
            spi_byte(8'h01, rx);
            #200; spi_cs = 1'b1; #500;
        end

        // 4. RUN_INTT slot 0 (0x15) and poll until ready
        spi_cs = 1'b0; #200;
        spi_byte(8'h15, rx);
        spi_byte(8'd0, rx);
        #200; spi_cs = 1'b1;

        rx = 8'h4B;
        while (rx === 8'h4B) begin
            #20000;
            spi_cs = 1'b0; #200;
            spi_byte(8'h01, rx);
            #200; spi_cs = 1'b1; #500;
        end

        // 5. READ_POLY slot 0 (0x12) and verify roundtrip == original poly
        spi_cs = 1'b0; #200;
        spi_byte(8'h12, rx);
        spi_byte(8'd0, rx);
        spi_byte(8'd0, rx); // prime byte
        for (k = 0; k < 256; k = k + 1) begin
            spi_byte(8'd0, word[7:0]);
            spi_byte(8'd0, word[15:8]);
            if (word !== ((k * 13 + 7) % 3329)) begin
                $display("FAIL coeff[%0d]: got %0d exp %0d", k, word, (k * 13 + 7) % 3329);
                $fatal(1);
            end
        end
        #200; spi_cs = 1'b1;

        $display("[PASS] sqc_mlkem_tb NTT -> INTT roundtrip verified for all 256 coeffs!");
        $finish;
    end
endmodule
