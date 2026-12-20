// 20 MHz clock from SLG47910 50 MHz oscillator via SLG_PLL
// 50 MHz * 24 / (2 * 6 * 5) = 20 MHz (PFD = 25 MHz, VCO = 600 MHz)
// Keeps full ALU/BRAM + ML-KEM critical paths cleanly inside RCworst timing.
module slg_pll_40m #(
    parameter FBDIV    = 24,
    parameter REFDIV   = 2,
    parameter POSTDIV1 = 6,
    parameter POSTDIV2 = 5
) (
    output wire clk_en,
    output wire clk_40m,
    output wire rst_n
);
    assign clk_en = 1'b1;

    wire pll_lock;
    SLG_PLL #(
        .FBDIV(FBDIV),
        .REFDIV(REFDIV),
        .POSTDIV1(POSTDIV1),
        .POSTDIV2(POSTDIV2),
        .BYPASS(0),
        .REF_CLK_SEL(0)
    ) u_pll (
        .EN(1'b1),
        .CLKOUT(clk_40m),
        .LOCK(pll_lock)
    );

    reg [7:0] rst_cnt = 8'd0;
    reg       rst_r   = 1'b0;
    always @(posedge clk_40m) begin
        if (!pll_lock) begin
            rst_cnt <= 8'd0;
            rst_r   <= 1'b0;
        end else if (rst_cnt != 8'hFF) begin
            rst_cnt <= rst_cnt + 8'd1;
            rst_r   <= 1'b0;
        end else begin
            rst_r   <= 1'b1;
        end
    end
    assign rst_n = rst_r;
endmodule
