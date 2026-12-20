// SQC-1 Quantum Engine Top-Level for Shrike-Fi (SLG47910)
// 1..9 qubits resident in 1024x16 BRAM; compact combinational BRAM mux + spi_cmd[2:0].
module sqc_quantum_top (
    output wire clk_en,
    input  wire spi_sck,
    input  wire spi_cs,
    input  wire spi_mosi,
    output wire spi_miso,
    output wire led
);
    wire clk, rst_n;
    slg_pll_40m u_pll (
        .clk_en(clk_en),
        .clk_40m(clk),
        .rst_n(rst_n)
    );

    reg        busy          = 1'b0;
    reg  [2:0] spi_cmd       = 3'd0;
    reg  [2:0] spi_hdr       = 3'd0;
    reg        spi_rd_active = 1'b0;
    reg  [7:0] spi_lo        = 8'd0;
    reg [23:0] cyc_cnt       = 24'd0;
    wire       cs_fall_p, cs_rise_p, rx_valid, tx_next_p, tx_done_p;
    wire [7:0] rx_byte;

    wire [9:0]  bram_addr;
    wire        bram_we;
    wire [15:0] bram_wdata;
    wire [15:0] bram_rdata;

    wire [7:0]  tx_byte;

    spi_slave_if u_spi (
        .clk(clk), .rst_n(rst_n),
        .spi_sck(spi_sck), .spi_cs(spi_cs), .spi_mosi(spi_mosi), .spi_miso(spi_miso),
        .busy(busy), .tx_byte(tx_byte),
        .cs_fall_p(cs_fall_p), .cs_rise_p(cs_rise_p),
        .rx_valid(rx_valid), .rx_byte(rx_byte), .tx_next_p(tx_next_p), .tx_done_p(tx_done_p)
    );

    bram_pingpong u_bram (
        .clk(clk),
        .addr(bram_addr),
        .wr_en(bram_we),
        .wr_data(bram_wdata),
        .rd_data(bram_rdata)
    );

    wire [2:0]         rf_ra;
    wire [1:0]         rf_rb;
    wire signed [15:0] rf_da, rf_db;
    wire               rf_we;
    wire [1:0]         rf_waddr;
    wire [2:0]         rf_a_mux = rf_we ? {1'b0, rf_waddr} : rf_ra;

    genvar gi;
    generate
        for (gi = 0; gi < 16; gi = gi + 1) begin : g_rf
            RAM32X1D #(.INIT(32'h0000_0000)) u_rf (
                .WCLK(clk), .WE(rf_we), .D(bram_rdata[gi]),
                .SPO(rf_da[gi]), .DPO(rf_db[gi]),
                .A0(rf_a_mux[0]), .A1(rf_a_mux[1]), .A2(rf_a_mux[2]), .A3(1'b0), .A4(1'b0),
                .DPRA0(rf_rb[0]), .DPRA1(rf_rb[1]), .DPRA2(1'b0), .DPRA3(1'b0), .DPRA4(1'b0)
            );
        end
    endgenerate

    reg        alu_start = 1'b0;
    wire       alu_out_v, alu_done;
    wire [1:0] alu_step;
    wire signed [15:0] alu_word;
    reg  [2:0] u_op      = 3'd0;

    clifford_alu u_alu (
        .clk(clk), .rst_n(rst_n),
        .start(alu_start), .op(u_op),
        .rf_ra(rf_ra), .rf_rb(rf_rb), .rf_da(rf_da), .rf_db(rf_db),
        .out_valid(alu_out_v), .out_step(alu_step), .out_word(alu_word),
        .done(alu_done)
    );

    localparam [2:0]
        S_IDLE      = 3'd0,
        S_INIT_CLR  = 3'd1,
        S_PAIR_SCAN = 3'd2,
        S_RD        = 3'd3,
        S_ALU_RUN   = 3'd4;

    reg [2:0] exec_st  = S_IDLE;
    reg [1:0] sub_st   = 2'd0;
    reg [8:0] scan_idx = 9'd0;
    reg [8:0] t_mask   = 9'd1;
    reg [8:0] u_ctrl   = 9'd0;
    reg [8:0] max_idx  = 9'd3;

    wire [8:0] idx1      = scan_idx | t_mask;
    wire [1:0] rw_sel    = (exec_st == S_ALU_RUN) ? alu_step : sub_st;
    wire [9:0] pair_addr = {rw_sel[1] ? idx1 : scan_idx, rw_sel[0]};
    wire [8:0] scan_next = scan_idx + 9'd1;
    wire       at_max    = (scan_idx == max_idx);
    wire       pair_hit  = (((scan_idx ^ u_ctrl) & (t_mask | u_ctrl)) == 9'd0);
    wire       spi_idle_rx    = rx_valid && !busy;
    wire       spi_start_clr  = spi_idle_rx && (spi_hdr == 3'd0) && (rx_byte[2:0] == 3'd5);
    wire       spi_start_read = spi_idle_rx && (spi_hdr == 3'd0) && (rx_byte[2:0] == 3'd4);
    wire       spi_start_wr   = spi_idle_rx && (spi_hdr == 3'd0) && (rx_byte[2:0] == 3'd3);
    wire       spi_start_gate = spi_idle_rx && (spi_hdr == 3'd3) && (spi_cmd == 3'd6);
    wire       spi_wr_byte    = spi_idle_rx && (spi_hdr != 3'd0) && (spi_cmd == 3'd3);
    wire       spi_wr_word    = spi_wr_byte && sub_st[0];
    wire       scan_rst       = spi_start_clr || spi_start_read || spi_start_wr || spi_start_gate;
    wire       rd_byte_adv    = !busy && (spi_cmd == 3'd4) && spi_rd_active && tx_done_p;
    wire       scan_inc       = ((rd_byte_adv || spi_wr_byte) && (sub_st == 2'd3)) ||
                                (exec_st == S_INIT_CLR && sub_st[1] && !at_max) ||
                                (exec_st == S_PAIR_SCAN && !pair_hit && !at_max) ||
                                (exec_st == S_ALU_RUN && alu_done && !at_max);

    assign tx_byte    = (spi_cmd == 3'd1 && spi_hdr == 3'd2) ? cyc_cnt[7:0]
                      : (spi_cmd == 3'd1 && spi_hdr == 3'd3) ? cyc_cnt[15:8]
                      : (spi_cmd == 3'd1 && spi_hdr == 3'd4) ? cyc_cnt[23:16]
                      : spi_rd_active ? (sub_st[0] ? bram_rdata[15:8] : bram_rdata[7:0])
                      : 8'h51;
    assign bram_addr  = (exec_st >= S_PAIR_SCAN) ? pair_addr : {scan_idx, sub_st[1]};
    assign rf_we      = (exec_st == S_RD);
    assign rf_waddr   = sub_st - 2'd1;
    assign bram_we    = (exec_st == S_INIT_CLR) || (exec_st == S_ALU_RUN && alu_out_v) || spi_wr_word;
    assign bram_wdata = (exec_st == S_INIT_CLR) ? {1'b0, (scan_idx == 9'd0 && !sub_st[1]), 14'd0}
                      : (exec_st == S_ALU_RUN)  ? alu_word
                      : {rx_byte, spi_lo};
    assign led        = busy;

    always @(posedge clk) begin
        alu_start <= 1'b0;

        if (!rst_n) begin
            busy          <= 1'b0;
            exec_st       <= S_IDLE;
            sub_st        <= 2'd0;
            scan_idx      <= 9'd0;
            max_idx       <= 9'd3;
            spi_rd_active <= 1'b0;
            cyc_cnt       <= 24'd0;
        end else begin
            if (cs_fall_p) begin
                spi_cmd       <= 3'd0;
                spi_hdr       <= 3'd0;
                spi_rd_active <= 1'b0;
            end else if (rx_valid) begin
                if (spi_hdr != 3'd4) spi_hdr <= spi_hdr + 3'd1;
                if (spi_hdr == 3'd0) begin
                    spi_cmd <= rx_byte[2:0];
                end else if (!busy) begin
                    if (spi_cmd == 3'd2) begin
                        if (spi_hdr == 3'd1)      max_idx[7:0] <= rx_byte;
                        else if (spi_hdr == 3'd2) max_idx[8]   <= rx_byte[0];
                    end else if (spi_cmd == 3'd3 && !sub_st[0]) begin
                        spi_lo <= rx_byte;
                    end else if (spi_cmd == 3'd4) begin
                        if (spi_hdr == 3'd3) spi_rd_active <= 1'b1;
                    end else if (spi_cmd == 3'd6) begin
                        if (spi_hdr == 3'd1)      u_ctrl[7:0] <= rx_byte;
                        else if (spi_hdr == 3'd2) t_mask[7:0] <= rx_byte;
                        else if (spi_hdr == 3'd3) begin
                            u_op      <= rx_byte[6:4];
                            t_mask[8] <= rx_byte[1];
                            u_ctrl[8] <= rx_byte[0];
                        end
                    end
                end
            end

            if (spi_start_clr || spi_start_gate) cyc_cnt <= 24'd0;
            else if (busy)                       cyc_cnt <= cyc_cnt + 24'd1;

            if (scan_rst)      scan_idx <= 9'd0;
            else if (scan_inc) scan_idx <= scan_next;

            if (scan_rst || (exec_st == S_RD && sub_st == 2'd0)) sub_st <= 2'd0;
            else if (exec_st == S_PAIR_SCAN && pair_hit)         sub_st <= 2'd1;
            else if (exec_st == S_INIT_CLR)                      sub_st <= sub_st + 2'd2;
            else if ((exec_st == S_RD) || rd_byte_adv || spi_wr_byte) sub_st <= sub_st + 2'd1;

            if (spi_start_clr) begin
                busy    <= 1'b1;
                exec_st <= S_INIT_CLR;
            end else if (spi_start_gate) begin
                busy    <= 1'b1;
                exec_st <= S_PAIR_SCAN;
            end else case (exec_st)
                S_INIT_CLR: begin
                    if (sub_st[1] && at_max) begin
                        busy    <= 1'b0;
                        exec_st <= S_IDLE;
                    end
                end

                S_PAIR_SCAN: begin
                    if (pair_hit) begin
                        exec_st <= S_RD;
                    end else if (at_max) begin
                        busy    <= 1'b0;
                        exec_st <= S_IDLE;
                    end
                end

                S_RD: begin
                    if (sub_st == 2'd0) begin
                        alu_start <= 1'b1;
                        exec_st   <= S_ALU_RUN;
                    end
                end

                S_ALU_RUN: begin
                    if (alu_done) begin
                        if (at_max) begin
                            busy    <= 1'b0;
                            exec_st <= S_IDLE;
                        end else begin
                            exec_st <= S_PAIR_SCAN;
                        end
                    end
                end
            endcase
        end
    end
endmodule
