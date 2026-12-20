// Mode-0 MSB-first SPI target oversampled at 40 MHz (keep SPI SCK <= 8 MHz).
// Byte 0 shifted out on MISO after CS falls is {7'b0100101, busy}:
//   0x4A = ready, 0x4B = busy.
module spi_slave_if (
    input  wire       clk,
    input  wire       rst_n,
    input  wire       spi_sck,
    input  wire       spi_cs,
    input  wire       spi_mosi,
    output wire       spi_miso,

    input  wire       busy,
    input  wire [7:0] tx_byte,
    output reg        cs_fall_p  = 1'b0,
    output reg        cs_rise_p  = 1'b0,
    output reg        rx_valid   = 1'b0,
    output reg  [7:0] rx_byte    = 8'd0,
    output reg        tx_next_p  = 1'b0,
    output reg        tx_done_p  = 1'b0
);
    reg [2:0] sck_s = 3'b000;
    reg [2:0] cs_s  = 3'b111;
    reg [1:0] mosi_s = 2'b00;

    always @(posedge clk) begin
        if (!rst_n) begin
            sck_s  <= 3'b000;
            cs_s   <= 3'b111;
            mosi_s <= 2'b00;
        end else begin
            sck_s  <= {sck_s[1:0], spi_sck};
            cs_s   <= {cs_s[1:0], spi_cs};
            mosi_s <= {mosi_s[0], spi_mosi};
        end
    end

    wire sck_rise = (sck_s[2:1] == 2'b01);
    wire sck_fall = (sck_s[2:1] == 2'b10);
    wire cs_fall  = (cs_s[2:1] == 2'b10);
    wire cs_rise  = (cs_s[2:1] == 2'b01);
    wire selected = !cs_s[1];

    reg [2:0] bit_cnt = 3'd0;
    reg [6:0] rx_sh   = 7'd0;
    reg [7:0] tx_sh   = 8'h4A;

    assign spi_miso = selected ? tx_sh[7] : 1'b0;

    always @(posedge clk) begin
        cs_fall_p <= 1'b0;
        cs_rise_p <= 1'b0;
        rx_valid  <= 1'b0;
        tx_next_p <= 1'b0;
        tx_done_p <= 1'b0;

        if (!rst_n) begin
            bit_cnt <= 3'd0;
            rx_sh   <= 7'd0;
            tx_sh   <= 8'h4A;
        end else if (cs_fall) begin
            bit_cnt   <= 3'd0;
            tx_sh     <= {7'b0100101, busy}; // 0x4A ready, 0x4B busy
            cs_fall_p <= 1'b1;
        end else if (cs_rise) begin
            cs_rise_p <= 1'b1;
        end else if (selected) begin
            if (sck_rise) begin
                rx_sh   <= {rx_sh[5:0], mosi_s[1]};
                bit_cnt <= bit_cnt + 3'd1;
                if (bit_cnt == 3'd7) begin
                    rx_byte   <= {rx_sh, mosi_s[1]};
                    rx_valid  <= 1'b1;
                    tx_next_p <= 1'b1;
                end
            end
            if (sck_fall) begin
                if (bit_cnt == 3'd0) begin
                    tx_sh     <= tx_byte;
                    tx_done_p <= 1'b1;
                end else
                    tx_sh <= {tx_sh[6:0], 1'b0};
            end
        end
    end
endmodule
