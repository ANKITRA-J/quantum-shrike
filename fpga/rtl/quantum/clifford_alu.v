// Ultra-compact streaming universal Clifford+T ALU ({NOP, X, Z, H, S, T}) on ONE 21-bit adder.
// Y = S*X*Z*S, Sdg = Z*S, Tdg = Z*S*T are expanded by the ESP32 scheduler with exact global phase.
module clifford_alu (
    input  wire               clk,
    input  wire               rst_n,
    input  wire               start,
    input  wire [2:0]         op,
    // Read-port addresses for the 32x16 LUTRAM (0..3 = a0_re..a1_im, 4 = constant 0)
    output reg  [2:0]         rf_ra     = 3'd4,
    output reg  [1:0]         rf_rb     = 2'd0,
    input  wire signed [15:0] rf_da,
    input  wire signed [15:0] rf_db,

    output wire               out_valid,
    output wire [1:0]         out_step,
    output wire signed [15:0] out_word,
    output reg                done      = 1'b0
);
    localparam [2:0]
        OP_NOP = 3'd0, OP_X = 3'd1, OP_Z = 3'd3, OP_H = 3'd4, OP_S = 3'd5, OP_T = 3'd7;
    localparam [13:0] K_INV_SQRT2 = 14'h2D41;

    reg        active   = 1'b0;
    reg        csd_busy = 1'b0;
    reg  [2:0] op_r     = 3'd0;
    reg  [1:0] step     = 2'd0;
    reg [3:0] cnt      = 4'd0;
    reg signed [16:0] v_r = 17'sd0;
    reg signed [16:0] acc = 17'sd0;

    reg sub_en, use_csd;
    always @(*) begin
        rf_ra = 3'd4; rf_rb = step; sub_en = 1'b0; use_csd = 1'b0;
        case (op_r)
            OP_X: rf_rb = {~step[1], step[0]};
            OP_Z: sub_en = step[1];
            OP_S: if (step[1]) begin rf_rb = {1'b1, ~step[0]}; sub_en = ~step[0]; end
            OP_H: begin
                use_csd = 1'b1;
                rf_ra   = {2'd0, step[0]};
                rf_rb   = {1'b1, step[0]};
                sub_en  = step[1];
            end
            OP_T: if (step[1]) begin
                use_csd = 1'b1;
                rf_ra   = 3'd2;
                rf_rb   = 2'd3;
                sub_en  = ~step[0];
            end
            default: ;
        endcase
    end

    wire k_bit = K_INV_SQRT2[cnt];
    wire signed [17:0] add_x = csd_busy ? {acc[16], acc} : {{2{rf_da[15]}}, rf_da};
    wire signed [17:0] add_y = csd_busy
        ? (k_bit ? {v_r[16], v_r} : 18'sd0)
        : (sub_en ? ~{{2{rf_db[15]}}, rf_db} : {{2{rf_db[15]}}, rf_db});
    wire [17:0] add_cin = (!csd_busy && sub_en) ? 18'd1 : 18'd0;
    wire signed [17:0] add_res = add_x + add_y + $signed(add_cin);

    wire csd_done_now = csd_busy && (cnt == 4'd13);
    wire step_commit  = active && ((!csd_busy && !use_csd) || csd_done_now);

    assign out_valid = step_commit;
    assign out_step  = step;
    assign out_word  = csd_busy ? add_res[16:1] : add_res[15:0];

    always @(posedge clk) begin
        done <= 1'b0;
        if (!rst_n) begin
            active   <= 1'b0;
            csd_busy <= 1'b0;
            step     <= 2'd0;
            cnt      <= 4'd0;
        end else if (start && !active) begin
            op_r     <= op;
            active   <= 1'b1;
            csd_busy <= 1'b0;
            step     <= 2'd0;
        end else if (active) begin
            if (!csd_busy && use_csd) begin
                v_r      <= add_res[16:0];
                acc      <= add_res[16] ? 17'sd8191 : 17'sd8192;
                csd_busy <= 1'b1;
                cnt      <= 4'd0;
            end else if (csd_busy && !csd_done_now) begin
                acc <= add_res[17:1];
                cnt <= cnt + 4'd1;
            end else if (step_commit) begin
                csd_busy <= 1'b0;
                if (step == 2'd3) begin
                    active <= 1'b0;
                    done   <= 1'b1;
                end else begin
                    step <= step + 2'd1;
                end
            end
        end
    end
endmodule
