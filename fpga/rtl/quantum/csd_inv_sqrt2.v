// Ultra-compact 14-cycle signed bit-serial 1/sqrt(2) (~11585 / 16384) scaler.
module csd_inv_sqrt2 (
    input  wire               clk,
    input  wire               rst_n,
    input  wire               in_valid,
    input  wire signed [17:0] v_in,
    output reg                out_valid = 1'b0,
    output wire signed [15:0] v_out,
    output reg                overflow  = 1'b0
);
    localparam [13:0] K_INV_SQRT2 = 14'h2D41; // 11585

    reg        busy = 1'b0;
    reg  [3:0] cnt  = 4'd0;
    reg signed [17:0] v_r = 18'sd0;
    reg signed [19:0] acc = 20'sd0;

    wire k_bit = K_INV_SQRT2[cnt];
    wire signed [20:0] step_sum = $signed({acc[19], acc}) + (k_bit ? $signed({{3{v_r[17]}}, v_r}) : 21'sd0);
    wire signed [19:0] res_20   = step_sum[20:1];
    wire               pos_ovf  = !res_20[19] && (|res_20[18:15]);
    wire               neg_ovf  =  res_20[19] && (!(&res_20[18:15]));

    assign v_out = acc[15:0];

    always @(posedge clk) begin
        out_valid <= 1'b0;
        if (!rst_n) begin
            busy     <= 1'b0;
            cnt      <= 4'd0;
            acc      <= 20'sd0;
            overflow <= 1'b0;
        end else if (in_valid && !busy) begin
            busy <= 1'b1;
            v_r  <= v_in;
            acc  <= v_in[17] ? 20'sd8191 : 20'sd8192;
            cnt  <= 4'd0;
        end else if (busy) begin
            acc <= res_20;
            if (cnt == 4'd13) begin
                busy      <= 1'b0;
                out_valid <= 1'b1;
                if (pos_ovf || neg_ovf) overflow <= 1'b1;
            end else begin
                cnt <= cnt + 4'd1;
            end
        end
    end
endmodule
