// 12-cycle MSB-first bit-serial interleaved modular multiplier mod q = 3329 (0 DSPs).
// Bit-exact match to sqc::mlkem::bitserial_modmul_3329 in ref/sqc_ref_mlkem.hpp.
module modmul_3329 (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        start,
    input  wire [11:0] a,
    input  wire [11:0] b,
    output reg         done = 1'b0,
    output reg  [11:0] p    = 12'd0
);
    localparam [12:0] Q = 13'd3329;

    reg        active = 1'b0;
    reg [3:0]  cnt    = 4'd0;
    reg [11:0] a_r    = 12'd0;
    reg [11:0] b_r    = 12'd0;
    reg [11:0] acc    = 12'd0;

    wire [12:0] acc2     = {acc, 1'b0};
    wire [12:0] acc2_sub = acc2 - Q;
    wire [11:0] acc2_red = acc2_sub[12] ? acc2[11:0] : acc2_sub[11:0];
    wire [12:0] acc_sum  = {1'b0, acc2_red} + (b_r[11] ? {1'b0, a_r} : 13'd0);
    wire [12:0] acc_sub  = acc_sum - Q;
    wire [11:0] acc_next = acc_sub[12] ? acc_sum[11:0] : acc_sub[11:0];

    always @(posedge clk) begin
        done <= 1'b0;
        if (!rst_n) begin
            active <= 1'b0;
            cnt    <= 4'd0;
            acc    <= 12'd0;
            p      <= 12'd0;
        end else if (start) begin
            active <= 1'b1;
            cnt    <= 4'd11;
            a_r    <= a;
            b_r    <= b;
            acc    <= 12'd0;
        end else if (active) begin
            acc <= acc_next;
            b_r <= {b_r[10:0], 1'b0};
            if (cnt == 4'd0) begin
                active <= 1'b0;
                p      <= acc_next;
                done   <= 1'b1;
            end else begin
                cnt <= cnt - 4'd1;
            end
        end
    end
endmodule

module mod_add_sub_3329 (
    input  wire [11:0] a,
    input  wire [11:0] b,
    output wire [11:0] sum,
    output wire [11:0] diff,
    output wire [11:0] half_sum
);
    localparam [12:0] Q = 13'd3329;
    wire [12:0] raw_sum  = {1'b0, a} + {1'b0, b};
    wire [12:0] sum_sub  = raw_sum - Q;
    wire [11:0] sum_red  = sum_sub[12] ? raw_sum[11:0] : sum_sub[11:0];
    wire [12:0] raw_diff = {1'b0, a} - {1'b0, b};
    wire [11:0] diff_red = raw_diff[12] ? (raw_diff + Q) : raw_diff[11:0];

    assign sum      = sum_red;
    assign diff     = diff_red;
    assign half_sum = sum_red[0] ? (sum_red[11:1] + 12'd1665) : {1'b0, sum_red[11:1]};
endmodule

// Unified 12-bit modular multiplier + combinational add/sub/halve sharing ONE (X+Y) mod 3329 reducer.
module mod_alu_3329 (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        start,
    input  wire [11:0] a,
    input  wire [11:0] b,
    input  wire        alu_sub,
    input  wire        alu_half,
    output wire [11:0] alu_out,
    output reg         done = 1'b0,
    output reg  [11:0] p    = 12'd0
);
    localparam [12:0] Q = 13'd3329;

    reg        active = 1'b0;
    reg [3:0]  cnt    = 4'd0;
    reg [11:0] a_r    = 12'd0;
    reg [11:0] b_r    = 12'd0;
    reg [11:0] acc    = 12'd0;

    wire [12:0] acc2     = {acc, 1'b0};
    wire [12:0] acc2_sub = acc2 - Q;
    wire [11:0] acc2_red = acc2_sub[12] ? acc2[11:0] : acc2_sub[11:0];

    wire [11:0] alu_b_neg = 12'd3329 - b;
    wire [11:0] x_in = active ? acc2_red : (alu_half ? {1'b0, a[11:1]} : a);
    wire [11:0] y_in = active
                     ? (b_r[11] ? a_r : 12'd0)
                     : (alu_half ? (a[0] ? 12'd1665 : 12'd0) : (alu_sub ? alu_b_neg : b));

    wire [12:0] acc_sum  = {1'b0, x_in} + {1'b0, y_in};
    wire [12:0] acc_sub  = acc_sum - Q;
    wire [11:0] acc_next = acc_sub[12] ? acc_sum[11:0] : acc_sub[11:0];

    assign alu_out = acc_next;

    always @(posedge clk) begin
        done <= 1'b0;
        if (!rst_n) begin
            active <= 1'b0;
            cnt    <= 4'd0;
            acc    <= 12'd0;
            p      <= 12'd0;
        end else if (start) begin
            active <= 1'b1;
            cnt    <= 4'd11;
            a_r    <= a;
            b_r    <= b;
            acc    <= 12'd0;
        end else if (active) begin
            acc <= acc_next;
            b_r <= {b_r[10:0], 1'b0};
            if (cnt == 4'd0) begin
                active <= 1'b0;
                p      <= acc_next;
                done   <= 1'b1;
            end else begin
                cnt <= cnt - 4'd1;
            end
        end
    end
endmodule
