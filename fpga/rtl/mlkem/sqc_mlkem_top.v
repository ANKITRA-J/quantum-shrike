// SQC-1 ML-KEM (FIPS 203, q = 3329) NTT/INTT Accelerator for Shrike-Fi (SLG47910)
// Unified 512x12 single-port BRAM (2 SLG_BRAM slices):
//   0..255 = Poly F[0:255], 256..511 = Twiddles (zetas 0:127, gammas 128:255).
// Supports SPI_K_LOAD_TWIDDLES(0x10), LOAD_POLY(0x11), READ_POLY(0x12), RUN_NTT(0x14), RUN_INTT(0x15).
module sqc_mlkem_top (
    output wire clk_en,
    input  wire spi_sck,
    input  wire spi_cs,
    input  wire spi_mosi,
    output wire spi_miso,
    output wire led
);
    wire clk, rst_n;
    // 50 MHz * 24 / (2 * 7 * 7) = 12.24 MHz (cleanly meets RCworst 13.26 MHz Fmax)
    slg_pll_40m #(.FBDIV(24), .REFDIV(2), .POSTDIV1(7), .POSTDIV2(7)) u_pll (
        .clk_en(clk_en),
        .clk_40m(clk),
        .rst_n(rst_n)
    );

    reg        busy = 1'b0;
    wire       cs_fall_p, cs_rise_p, rx_valid, tx_next_p, tx_done_p;
    wire [7:0] rx_byte;
    wire [7:0] tx_byte;

    spi_slave_if u_spi (
        .clk(clk), .rst_n(rst_n),
        .spi_sck(spi_sck), .spi_cs(spi_cs), .spi_mosi(spi_mosi), .spi_miso(spi_miso),
        .busy(busy), .tx_byte(tx_byte),
        .cs_fall_p(cs_fall_p), .cs_rise_p(cs_rise_p),
        .rx_valid(rx_valid), .rx_byte(rx_byte), .tx_next_p(tx_next_p), .tx_done_p(tx_done_p)
    );

    // Unified 512x12 single-port BRAM (2 SLG_BRAM slices)
    reg  [11:0] mem [0:511];
    reg  [11:0] bram_rdata = 12'd0;
    wire [8:0]  bram_addr;
    wire        bram_we;
    wire [11:0] bram_wdata;

    always @(posedge clk) begin
        if (bram_we) mem[bram_addr] <= bram_wdata;
        bram_rdata <= mem[bram_addr];
    end

    localparam [3:0]
        S_IDLE      = 4'd0,
        S_BF_RD_U   = 4'd1,
        S_BF_RD_Z   = 4'd2,
        S_BF_RD_V   = 4'd3,
        S_BF_START  = 4'd4,
        S_BF_INTT1  = 4'd5,
        S_BF_INTT2  = 4'd6,
        S_BF_INTT3  = 4'd7,
        S_BF_MUL    = 4'd8,
        S_BF_WR_V   = 4'd9;

    reg [3:0]  st            = S_IDLE;
    reg        is_intt       = 1'b0;
    reg [2:0]  stg           = 3'd0;
    reg [6:0]  p             = 7'd0;
    reg [11:0] u_r           = 12'd0;
    reg [11:0] v_r           = 12'd0;
    reg [11:0] t_r           = 12'd0;

    // SPI framing
    reg [7:0]  spi_cmd       = 8'd0;
    reg [1:0]  spi_hdr       = 2'd0;
    reg        spi_slot      = 1'b0; // 0 = Poly, 1 = Twiddles
    reg [7:0]  spi_wptr      = 8'd0;
    reg        spi_wr_hi     = 1'b0;
    reg [7:0]  spi_lo        = 8'd0;
    reg        spi_rd_active = 1'b0;

    // Bit-insert butterfly index and twiddle generator (bf_v = bf_u | bf_mask)
    wire [6:0] pk = is_intt ? ~p : p;
    reg  [7:0] bf_u, bf_mask;
    reg  [6:0] bf_k;
    always @(*) begin
        case (stg)
            3'd7:    begin bf_u = {1'b0, p};             bf_mask = 8'h80; bf_k = 7'd1; end
            3'd6:    begin bf_u = {p[6], 1'b0, p[5:0]};  bf_mask = 8'h40; bf_k = {6'd1, pk[6]}; end
            3'd5:    begin bf_u = {p[6:5], 1'b0, p[4:0]};bf_mask = 8'h20; bf_k = {5'd1, pk[6:5]}; end
            3'd4:    begin bf_u = {p[6:4], 1'b0, p[3:0]};bf_mask = 8'h10; bf_k = {4'd1, pk[6:4]}; end
            3'd3:    begin bf_u = {p[6:3], 1'b0, p[2:0]};bf_mask = 8'h08; bf_k = {3'd1, pk[6:3]}; end
            3'd2:    begin bf_u = {p[6:2], 1'b0, p[1:0]};bf_mask = 8'h04; bf_k = {2'd1, pk[6:2]}; end
            default: begin bf_u = {p[6:1], 1'b0, p[0]};  bf_mask = 8'h02; bf_k = {1'd1, pk[6:1]}; end
        endcase
    end
    wire [7:0] bf_v = bf_u | bf_mask;

    // Single unified 12-bit modular ALU (multiply + combinational add/sub/halve)
    wire        alu_start = (st == S_BF_START && !is_intt) || (st == S_BF_INTT3);
    wire        alu_sub   = (st == S_BF_START && is_intt)  || (st == S_BF_WR_V && !is_intt);
    wire        alu_half  = (st == S_BF_INTT2) || (st == S_BF_WR_V && is_intt);
    wire        alu_done;
    wire [11:0] alu_p, alu_out;

    wire [11:0] alu_a = ((st == S_BF_START && !is_intt) || (st == S_BF_INTT3)) ? t_r
                      : (st == S_BF_START || st == S_BF_INTT1)                 ? bram_rdata
                      : (st == S_BF_WR_V && is_intt)                           ? alu_p
                                                                               : u_r;

    wire [11:0] alu_b = (st == S_BF_START && is_intt) || (st == S_BF_INTT1) ? u_r
                      : (st == S_BF_INTT3)                                  ? v_r
                      : (st == S_BF_MUL || st == S_BF_WR_V)                 ? alu_p
                                                                            : bram_rdata;

    mod_alu_3329 u_alu (
        .clk(clk), .rst_n(rst_n), .start(alu_start),
        .a(alu_a), .b(alu_b),
        .alu_sub(alu_sub), .alu_half(alu_half),
        .alu_out(alu_out), .done(alu_done), .p(alu_p)
    );

    wire spi_payload = (spi_cmd == 8'h10 && spi_hdr != 2'd0) ||
                       (spi_cmd == 8'h11 && spi_hdr == 2'd2);
    wire spi_mem_wr  = rx_valid && !busy && spi_payload && spi_wr_hi;
    wire p_last      = (p == 7'd127);

    assign tx_byte = spi_rd_active
                   ? (spi_wr_hi ? {4'd0, bram_rdata[11:8]} : bram_rdata[7:0])
                   : 8'h50; // FPGA_MLKEM personality ID
    assign led     = busy;

    assign bram_addr =
        (st == S_BF_RD_U || st == S_BF_MUL)                      ? {1'b0, bf_u} :
        (st == S_BF_RD_Z)                                        ? {2'b10, bf_k} :
        (st == S_BF_RD_V || st == S_BF_START || st == S_BF_WR_V) ? {1'b0, bf_v} :
                                                                   {spi_slot, spi_wptr};

    assign bram_we =
        spi_mem_wr ||
        (st == S_BF_MUL && alu_done) ||
        (st == S_BF_WR_V);

    assign bram_wdata =
        spi_mem_wr                  ? {rx_byte[3:0], spi_lo} :
        (st == S_BF_MUL && is_intt) ? u_r :
                                      alu_out;

    wire spi_idle_rx  = rx_valid && !busy;
    wire spi_start_bf = spi_idle_rx && (spi_hdr == 2'd1) && (spi_cmd == 8'h14 || spi_cmd == 8'h15);

    wire wptr_clr    = spi_idle_rx && ((spi_hdr == 2'd0 && rx_byte == 8'h10) ||
                                       (spi_hdr == 2'd1 && (spi_cmd == 8'h11 || spi_cmd == 8'h12)));
    wire rd_byte_adv = !busy && (spi_cmd == 8'h12) && spi_rd_active && tx_done_p;
    wire wptr_inc    = (spi_idle_rx && spi_payload && spi_wr_hi) || (rd_byte_adv && spi_wr_hi);

    always @(posedge clk) begin
        if (!rst_n) begin
            busy          <= 1'b0;
            st            <= S_IDLE;
            spi_cmd       <= 8'd0;
            spi_hdr       <= 2'd0;
            spi_wr_hi     <= 1'b0;
            spi_rd_active <= 1'b0;
        end else begin
            if (cs_fall_p) begin
                spi_cmd       <= 8'd0;
                spi_hdr       <= 2'd0;
                spi_wr_hi     <= 1'b0;
                spi_rd_active <= 1'b0;
            end else begin
                if (rx_valid) begin
                    if (spi_hdr != 2'd2) spi_hdr <= spi_hdr + 2'd1;
                    if (spi_hdr == 2'd0) spi_cmd <= rx_byte;
                end
                if (spi_idle_rx && spi_hdr == 2'd0)                   spi_wr_hi <= 1'b0;
                else if (wptr_clr)                                    spi_wr_hi <= 1'b0;
                else if ((spi_idle_rx && spi_payload) || rd_byte_adv) spi_wr_hi <= ~spi_wr_hi;

                if (spi_idle_rx && spi_hdr == 2'd2 && spi_cmd == 8'h12) spi_rd_active <= 1'b1;
            end

            if (wptr_clr)      spi_wptr <= 8'd0;
            else if (wptr_inc) spi_wptr <= spi_wptr + 8'd1;

            if (spi_idle_rx && spi_payload && !spi_wr_hi) spi_lo <= rx_byte;

            if (spi_idle_rx && spi_hdr == 2'd0 && rx_byte == 8'h10)      spi_slot <= 1'b1;
            else if (spi_idle_rx && spi_hdr == 2'd1 && spi_cmd == 8'h11) spi_slot <= 1'b0;
            else if (spi_idle_rx && spi_hdr == 2'd1 && spi_cmd == 8'h12) spi_slot <= (rx_byte[1:0] == 2'd3);

            if (spi_start_bf) begin
                p       <= 7'd0;
                busy    <= 1'b1;
                is_intt <= (spi_cmd == 8'h15);
                stg     <= (spi_cmd == 8'h15) ? 3'd1 : 3'd7;
                st      <= S_BF_RD_U;
            end else case (st)
                S_BF_RD_U: st <= S_BF_RD_Z;
                S_BF_RD_Z: begin u_r <= bram_rdata; st <= S_BF_RD_V; end
                S_BF_RD_V: begin t_r <= bram_rdata; st <= S_BF_START; end

                S_BF_START: begin
                    if (is_intt) begin
                        v_r <= alu_out; // (v - u) mod q
                        st  <= S_BF_INTT1;
                    end else begin
                        st <= S_BF_MUL;
                    end
                end
                S_BF_INTT1: begin u_r <= alu_out; st <= S_BF_INTT2; end // (v + u) mod q
                S_BF_INTT2: begin u_r <= alu_out; st <= S_BF_INTT3; end // (v + u)/2 mod q
                S_BF_INTT3: st <= S_BF_MUL;

                S_BF_MUL: if (alu_done) st <= S_BF_WR_V;

                S_BF_WR_V: begin
                    p <= p + 7'd1;
                    if (!p_last) begin
                        st <= S_BF_RD_U;
                    end else if (stg == (is_intt ? 3'd7 : 3'd1)) begin
                        busy <= 1'b0;
                        st   <= S_IDLE;
                    end else begin
                        stg <= is_intt ? (stg + 3'd1) : (stg - 3'd1);
                        st  <= S_BF_RD_U;
                    end
                end

                default: ;
            endcase
        end
    end
endmodule
