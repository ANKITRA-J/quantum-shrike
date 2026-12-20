// Single-bank 1024 x 16-bit in-place state-vector BRAM (4 SLG_BRAM slices, zero ping-pong muxes).
// Address = {amp_idx[8:0], is_im} where is_im=0 is re[15:0] and is_im=1 is im[15:0].
module bram_pingpong (
    input  wire        clk,
    input  wire [9:0]  addr,
    input  wire        wr_en,
    input  wire [15:0] wr_data,
    output reg  [15:0] rd_data = 16'd0
);
    reg [15:0] mem [0:1023];

    always @(posedge clk) begin
        if (wr_en) mem[addr] <= wr_data;
        rd_data <= mem[addr];
    end
endmodule
