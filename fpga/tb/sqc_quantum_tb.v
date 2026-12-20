`timescale 1ns/1ps
module sqc_quantum_tb;
    wire clk_en;
    reg  spi_sck  = 1'b0;
    reg  spi_cs   = 1'b1;
    reg  spi_mosi = 1'b0;
    wire spi_miso;
    wire led;

    sqc_quantum_top dut (
        .clk_en(clk_en),
        .spi_sck(spi_sck), .spi_cs(spi_cs),
        .spi_mosi(spi_mosi), .spi_miso(spi_miso),
        .led(led)
    );

    // Bit-banged 2.5 MHz SPI transfer (Mode 0, matching ESP32-S3 run_spi_hz)
    task spi_byte(input [7:0] tx, output [7:0] rx);
        integer i;
    begin
        rx = 8'd0;
        for (i = 7; i >= 0; i = i - 1) begin
            spi_mosi = tx[i];
            #200;
            spi_sck = 1'b1;
            rx[i] = spi_miso;
            #200;
            spi_sck = 1'b0;
        end
    end
    endtask

    reg [7:0] rx;
    reg [31:0] amp_tmp;
    reg [31:0] amps [0:7];
    integer k;

    initial begin
        // Wait for simulated SLG_PLL reset release (~256 cycles @ 20 MHz = 12.8 us)
        #15000;

        // 1. SET_CONFIG(max_idx = 3 for 2 qubits)
        spi_cs = 1'b0; #200;
        spi_byte(8'h02, rx);
        if (rx !== 8'h4A) begin $display("Expected READY 0x4A, got 0x%02x", rx); $fatal(1); end
        spi_byte(8'd3, rx); spi_byte(8'd0, rx);
        #200; spi_cs = 1'b1; #500; #500;

        // 2. INIT_ZERO (0x05) and poll until ready
        spi_cs = 1'b0; #200;
        spi_byte(8'h05, rx);
        #200; spi_cs = 1'b1; #500; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin
            #2000;
            spi_cs = 1'b0; #200;
            spi_byte(8'h01, rx);
            #200; spi_cs = 1'b1; #500; #500;
        end

        // 3. EXEC_GATE H(0): ctrl=0, tmask=1, op=4 -> bytes {00, 01, 40}
        spi_cs = 1'b0; #200;
        spi_byte(8'h06, rx);
        spi_byte(8'h00, rx); spi_byte(8'h01, rx); spi_byte(8'h40, rx);
        #200; spi_cs = 1'b1; #500; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin
            #2000;
            spi_cs = 1'b0; #200;
            spi_byte(8'h01, rx);
            #200; spi_cs = 1'b1; #500; #500;
        end

        // 4. EXEC_GATE CNOT(ctrl=0, tgt=1): ctrl=1, tmask=2, op=1 -> bytes {01, 02, 10}
        spi_cs = 1'b0; #200;
        spi_byte(8'h06, rx);
        spi_byte(8'h01, rx); spi_byte(8'h02, rx); spi_byte(8'h10, rx);
        #200; spi_cs = 1'b1; #500; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin
            #2000;
            spi_cs = 1'b0; #200;
            spi_byte(8'h01, rx);
            #200; spi_cs = 1'b1; #500; #500;
        end

        // 4. READ_STATE(4 amplitudes = 16 bytes)
        spi_cs = 1'b0; #200;
        spi_byte(8'h04, rx);
        spi_byte(8'd4, rx);
        spi_byte(8'd0, rx);
        spi_byte(8'd0, rx); // prime byte
        for (k = 0; k < 4; k = k + 1) begin
            // Sequential BRAM readout: re_lo, re_hi, im_lo, im_hi -> pack {re, im}
            spi_byte(8'd0, amp_tmp[23:16]);
            spi_byte(8'd0, amp_tmp[31:24]);
            spi_byte(8'd0, amp_tmp[7:0]);
            spi_byte(8'd0, amp_tmp[15:8]);
            amps[k] = amp_tmp;
            $display("amp[%0d] = 0x%08x", k, amp_tmp);
        end
        #200; spi_cs = 1'b1; #500;

        if (amps[0] !== 32'h2D41_0000 || amps[1] !== 32'h0000_0000 ||
            amps[2] !== 32'h0000_0000 || amps[3] !== 32'h2D41_0000) begin
            $display("FAIL Bell state mismatch");
            $fatal(1);
        end

        $display("[PASS] sqc_quantum_tb Bell pair |00>+|11> verified");

        // 5. 3-qubit GHZ(|000>+|111>) to verify consecutive nonzero butterfly pairs
        spi_cs = 1'b0; #200;
        spi_byte(8'h02, rx); spi_byte(8'd7, rx); spi_byte(8'd0, rx);
        #200; spi_cs = 1'b1; #500; #500;

        spi_cs = 1'b0; #200; spi_byte(8'h05, rx); #200; spi_cs = 1'b1; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin #2000; spi_cs = 1'b0; #200; spi_byte(8'h01, rx); #200; spi_cs = 1'b1; #500; end

        // H(0), CNOT(0->1), CNOT(1->2)
        spi_cs = 1'b0; #200; spi_byte(8'h06, rx); spi_byte(8'h00, rx); spi_byte(8'h01, rx); spi_byte(8'h40, rx); #200; spi_cs = 1'b1; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin #2000; spi_cs = 1'b0; #200; spi_byte(8'h01, rx); #200; spi_cs = 1'b1; #500; end

        spi_cs = 1'b0; #200; spi_byte(8'h06, rx); spi_byte(8'h01, rx); spi_byte(8'h02, rx); spi_byte(8'h10, rx); #200; spi_cs = 1'b1; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin #2000; spi_cs = 1'b0; #200; spi_byte(8'h01, rx); #200; spi_cs = 1'b1; #500; end

        spi_cs = 1'b0; #200; spi_byte(8'h06, rx); spi_byte(8'h02, rx); spi_byte(8'h04, rx); spi_byte(8'h10, rx); #200; spi_cs = 1'b1; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin #2000; spi_cs = 1'b0; #200; spi_byte(8'h01, rx); #200; spi_cs = 1'b1; #500; end

        spi_cs = 1'b0; #200;
        spi_byte(8'h04, rx); spi_byte(8'd8, rx); spi_byte(8'd0, rx); spi_byte(8'd0, rx);
        for (k = 0; k < 8; k = k + 1) begin
            spi_byte(8'd0, amp_tmp[23:16]); spi_byte(8'd0, amp_tmp[31:24]);
            spi_byte(8'd0, amp_tmp[7:0]);   spi_byte(8'd0, amp_tmp[15:8]);
            amps[k] = amp_tmp;
        end
        #200; spi_cs = 1'b1; #500;

        if (amps[0] !== 32'h2D41_0000 || amps[7] !== 32'h2D41_0000 ||
            amps[1] !== 32'd0 || amps[2] !== 32'd0 || amps[3] !== 32'd0 ||
            amps[4] !== 32'd0 || amps[5] !== 32'd0 || amps[6] !== 32'd0) begin
            $display("FAIL GHZ-3 state mismatch (amp0=0x%08x amp7=0x%08x)", amps[0], amps[7]);
            $fatal(1);
        end

        $display("[PASS] sqc_quantum_tb GHZ-3 |000>+|111> verified");

        // 6. WRITE_STATE (0x03) arbitrary state for tiling + read 24-bit cycle telemetry (0x01)
        // Set max_idx = 3 (2 qubits), write |01> = +1.0 (0x4000, 0x0000), others 0, run H(0), readback & check cyc>0
        spi_cs = 1'b0; #200; spi_byte(8'h02, rx); spi_byte(8'd3, rx); spi_byte(8'd0, rx); #200; spi_cs = 1'b1; #500;
        spi_cs = 1'b0; #200;
        spi_byte(8'h03, rx);
        // amp[0]=0, amp[1]=(0x4000, 0), amp[2]=0, amp[3]=0
        spi_byte(8'h00, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx);
        spi_byte(8'h00, rx); spi_byte(8'h40, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx);
        spi_byte(8'h00, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx);
        spi_byte(8'h00, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx); spi_byte(8'h00, rx);
        #200; spi_cs = 1'b1; #500;

        // Apply H(0): (|00> - |01>)/sqrt(2) -> amp[0]=+0x2D41, amp[1]=-0x2D41 (0xD2BF)
        spi_cs = 1'b0; #200; spi_byte(8'h06, rx); spi_byte(8'h00, rx); spi_byte(8'h01, rx); spi_byte(8'h40, rx); #200; spi_cs = 1'b1; #500;
        rx = 8'h4B;
        while (rx === 8'h4B) begin #2000; spi_cs = 1'b0; #200; spi_byte(8'h01, rx); #200; spi_cs = 1'b1; #500; end

        // Read 24-bit hardware cycle telemetry
        spi_cs = 1'b0; #200;
        spi_byte(8'h01, rx);
        spi_byte(8'h00, amp_tmp[31:24]); // 0x51
        spi_byte(8'h00, amp_tmp[7:0]);   // cyc[7:0]
        spi_byte(8'h00, amp_tmp[15:8]);  // cyc[15:8]
        spi_byte(8'h00, amp_tmp[23:16]); // cyc[23:16]
        #200; spi_cs = 1'b1; #500;
        if (amp_tmp[31:24] !== 8'h51 || amp_tmp[23:0] == 24'd0) begin
            $display("FAIL GET_INFO telemetry: id=0x%02x cyc=%0d", amp_tmp[31:24], amp_tmp[23:0]);
            $fatal(1);
        end
        $display("[PASS] WRITE_STATE & telemetry verified (cyc=%0d)", amp_tmp[23:0]);

        spi_cs = 1'b0; #200;
        spi_byte(8'h04, rx); spi_byte(8'd2, rx); spi_byte(8'd0, rx); spi_byte(8'd0, rx);
        for (k = 0; k < 2; k = k + 1) begin
            spi_byte(8'd0, amp_tmp[23:16]); spi_byte(8'd0, amp_tmp[31:24]);
            spi_byte(8'd0, amp_tmp[7:0]);   spi_byte(8'd0, amp_tmp[15:8]);
            amps[k] = amp_tmp;
        end
        #200; spi_cs = 1'b1; #500;
        if (amps[0] !== 32'h2D41_0000 || amps[1] !== 32'hD2BF_0000) begin
            $display("FAIL WRITE_STATE H(|01>): amp0=0x%08x amp1=0x%08x", amps[0], amps[1]);
            $fatal(1);
        end
        $display("[PASS] sqc_quantum_tb WRITE_STATE -> H(|01>) verified");
        $finish;
    end
endmodule
