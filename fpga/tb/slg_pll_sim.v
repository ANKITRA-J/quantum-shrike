`timescale 1ns/1ps
// Behavioral simulation model of Renesas SLG_PLL for standalone iverilog testbenches.
// Matches forgefpga-flow/synth/pll_cells.v ports/parameters (not used during synthesis).
module SLG_PLL #(
    parameter FBDIV = 40,
    parameter REFDIV = 2,
    parameter POSTDIV1 = 4,
    parameter POSTDIV2 = 2,
    parameter BYPASS = 0,
    parameter REF_CLK_SEL = 0
) (
    input  wire EN,
    output reg  CLKOUT = 1'b0,
    output reg  LOCK   = 1'b0
);
    real half_period_ns;
    initial begin
        half_period_ns = (BYPASS != 0)
            ? 10.0
            : (1000.0 / (2.0 * (50.0 * FBDIV / (REFDIV * POSTDIV1 * POSTDIV2))));
        #100;
        LOCK = EN;
    end
    always begin
        #(half_period_ns);
        if (EN) CLKOUT = ~CLKOUT;
        else    CLKOUT = 1'b0;
    end
endmodule
