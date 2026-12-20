// T330 D6: the ECC block of the host's register window, page 0xD (0x101AD000 +): modular arithmetic for P-256 and P-384 on an operand RAM;
// the point arithmetic stays in the driver. Byte registers on the 8-bit cw bus in cpu_clk; an unmapped read returns 0.
//   000-2FF R/W operand RAM: 16 slots of 48 bytes, slot k at k*0x30, little-endian (byte 0 lowest); slot 15 holds the modulus p
//   300-303 W   N0 = -p^-1 mod 2^32, little-endian          304 W DST slot (3:0)   305 W A slot (3:0)   306 W B slot (3:0)
//   307 W       CTRL: 1:0 op (0 Montgomery A*B*2^-32n mod p, 1 A+B mod p, 2 A-B mod p; 3 is not started), 2 size (0: n = 8 words, 1: n = 12)
//               writing CTRL starts the operation
//   308 R       STATUS b0 busy (set by the write that starts, so the next read sees it)
// Operands are below p and the result is below p; DST may equal A or B. While busy a write to the RAM, N0, DST, A, B or CTRL is ignored and
// a read of the RAM returns what the engine happens to read. The words of a slot above n are neither read nor written.
// Engine: the RAM is four byte lanes of distributed RAM (192 words, async read, one write port: the bus when idle, the engine when busy);
// the scratch array t[0..15] is a second one. Montgomery is CIOS, word-serial: per word of B one streaming pass A*b_i, the factor m = t0*N0
// (the same multiplier), one pass p*m shifted down a word; n+2 steps a pass, one step a clock through a 6-stage pipeline (four 16x16
// products in DSP48, their sum, + t, + carry); the carry is the only loop. Then t (n+1 words) is reduced once: a compare pass t-p, a copy
// pass writing t or t-p to DST. Add: t = A+B (carry in t[n]), the same reduce. Sub: t = A-B, DST = t+p when it borrowed, else t. The word
// passes of add, sub and the reduce take two clocks a word. Clocks from the CTRL write to busy = 0 (tb_ecc, the same for every operand):
//   n = 8 (256 bit): Montgomery 355, add 54, sub 35.   n = 12 (384 bit): Montgomery 627, add 78, sub 51.
`timescale 1ns / 1ps
module crypto_ecc (
    input  wire        clk,
    input  wire        we,
    input  wire [11:0] addr,
    input  wire [7:0]  wdata,
    output reg  [7:0]  rdata = 8'h00
);
    localparam [7:0] PBASE = 8'd180;                    // slot 15 * 12 words

    localparam [3:0] S_IDLE = 4'd0, S_LDB = 4'd1, S_P1 = 4'd2, S_P1D = 4'd3, S_MM = 4'd4, S_MMD = 4'd5, S_P3 = 4'd6, S_P3D = 4'd7,
                     S_ALU = 4'd8, S_ADN = 4'd9;
    localparam [2:0] J_ADD = 3'd0, J_SUB = 3'd1, J_CMP = 3'd2, J_FSUB = 3'd3, J_FCPY = 3'd4, J_FADD = 3'd5;
    localparam [1:0] K_P1 = 2'd0, K_M = 2'd1, K_P3 = 2'd2;

    reg        busy = 1'b0;
    reg [31:0] n0 = 32'd0;
    reg [3:0]  dst_r = 4'd0, a_r = 4'd0, b_r = 4'd0;
    reg [3:0]  n = 4'd8;
    reg [7:0]  abase = 8'd0, bbase = 8'd0, dbase = 8'd0;
    reg [3:0]  state = S_IDLE;
    reg [2:0]  job = J_ADD;
    reg [1:0]  pk = K_P1;
    reg [3:0]  i = 4'd0, jj = 4'd0, aj = 4'd0;
    reg        ph = 1'b0, c = 1'b0;
    reg [31:0] ra = 32'd0;

    // ---------------- memories
    reg [7:0]  m0 [0:191];
    reg [7:0]  m1 [0:191];
    reg [7:0]  m2 [0:191];
    reg [7:0]  m3 [0:191];
    reg [31:0] tm [0:15];

    wire        bus_ram = (addr < 12'h300);
    wire        wr_ram  = we & ~busy & bus_ram;

    // the job decode: which operands, which operation, where the result goes
    wire        xs_ram = (job == J_ADD) || (job == J_SUB);
    wire        ys_en  = (job != J_FCPY);
    wire        asub   = (job == J_SUB) || (job == J_CMP) || (job == J_FSUB);
    wire        wr_t   = (job == J_ADD) || (job == J_SUB);
    wire        wr_d   = (job == J_FSUB) || (job == J_FCPY) || (job == J_FADD);
    wire [7:0]  ybase  = xs_ram ? bbase : PBASE;
    wire [3:0]  alast  = wr_d ? n - 4'd1 : n;
    // engine read address and RAM write
    reg  [7:0]  raddr_e;
    always @* begin
        case (state)
            S_LDB:   raddr_e = bbase + {4'd0, i};
            S_P1:    raddr_e = abase + {4'd0, jj};
            S_P3:    raddr_e = PBASE + {4'd0, jj};
            S_ALU:   raddr_e = (ph ? ybase : abase) + {4'd0, aj};
            default: raddr_e = 8'd0;
        endcase
    end
    wire [7:0]  raddr = busy ? raddr_e : addr[9:2];
    wire [31:0] rword = {m3[raddr], m2[raddr], m1[raddr], m0[raddr]};

    wire [31:0] yv     = (ys_en && aj != n) ? rword : 32'd0;
    wire [32:0] asum  = {1'b0, ra} + {1'b0, yv} + {32'd0, c};
    wire [32:0] adif  = {1'b0, ra} - {1'b0, yv} - {32'd0, c};
    wire [32:0] ares  = asub ? adif : asum;


    wire        alu_wr   = (state == S_ALU) && ph;
    // T330 D6 timing (host run of 3f3df7b71, WNS -0.169 ns: the read address, the RAM read, the 33-bit add and the RAM's write data in one
    // clock): the result word is registered and written one clock later, beside the next word's first read (an address of another slot or word,
    // slots are 12 words apart); the last word of a pass is written in S_ADN, before the next pass reads. The clock counts stay.
    reg         aw_d = 1'b0, aw_t = 1'b0;                    // a result word waits for the RAM (DST) or for t
    reg  [3:0]  aw_a = 4'd0;
    reg  [31:0] aw_wd = 32'd0;
    always @(posedge clk) begin
        aw_d  <= alu_wr && wr_d;
        aw_t  <= alu_wr && wr_t;
        aw_a  <= aj;
        aw_wd <= ares[31:0];
    end
    wire [7:0]  waddr    = busy ? (dbase + {4'd0, aw_a}) : addr[9:2];
    wire [31:0] wd       = busy ? aw_wd : {4{wdata}};
    wire [3:0]  lane     = busy ? {4{aw_d}} : (wr_ram ? (4'b0001 << addr[1:0]) : 4'b0000);
    always @(posedge clk) if (lane[0]) m0[waddr] <= wd[7:0];
    always @(posedge clk) if (lane[1]) m1[waddr] <= wd[15:8];
    always @(posedge clk) if (lane[2]) m2[waddr] <= wd[23:16];
    always @(posedge clk) if (lane[3]) m3[waddr] <= wd[31:24];

    // ---------------- the Montgomery pipeline: v[k] / jt[k] is the token in stage k+1
    reg [31:0] xr = 32'd0, sr = 32'd0;
    reg [31:0] pll = 32'd0, plh = 32'd0, phl = 32'd0, phh = 32'd0;
    reg [32:0] mid = 33'd0;
    reg [31:0] lo = 32'd0, hi = 32'd0;
    reg [63:0] p64 = 64'd0, pt = 64'd0;
    reg [31:0] tin_r = 32'd0, cc = 32'd0;
    reg [4:0]  v = 5'd0;
    reg [3:0]  jt0 = 4'd0, jt1 = 4'd0, jt2 = 4'd0, jt3 = 4'd0, jt4 = 4'd0;

    wire        in_mm = (state == S_MM);
    wire        issue = (state == S_P1) || (state == S_P3) || in_mm;
    wire [3:0]  taddr = (state == S_ALU) ? aj : in_mm ? 4'd0 : jt2;
    wire [31:0] tword = tm[taddr];
    wire [31:0] x_issue = in_mm ? tword : (jj >= n) ? 32'd0 : rword;
    wire        tzero = (pk == K_P1) && ((i == 4'd0) || (jt2 == n + 4'd1));
    wire [63:0] s6 = pt + {32'd0, cc};
    wire        mac_we = v[4] && (pk != K_M) && !((pk == K_P3) && (jt4 == 4'd0));
    wire [3:0]  mac_wa = (pk == K_P3) ? jt4 - 4'd1 : jt4;
    wire        t_we = aw_t || mac_we;                     // never both: the MAC writes only while v runs, which S_ALU and S_ADN wait for
    wire [3:0]  t_wa = aw_t ? aw_a : mac_wa;
    wire [31:0] t_wd = aw_t ? aw_wd : s6[31:0];
    always @(posedge clk) if (t_we) tm[t_wa] <= t_wd;

    task start_alu(input [2:0] j);
        begin job <= j; aj <= 4'd0; ph <= 1'b0; c <= 1'b0; state <= S_ALU; end
    endtask

    always @(posedge clk) begin
        // datapath, every clock
        xr <= x_issue;
        v <= {v[3:0], issue};
        jt0 <= jj; jt1 <= jt0; jt2 <= jt1; jt3 <= jt2; jt4 <= jt3;
        pll <= xr[15:0] * sr[15:0];
        plh <= xr[15:0] * sr[31:16];
        phl <= xr[31:16] * sr[15:0];
        phh <= xr[31:16] * sr[31:16];
        mid <= {1'b0, plh} + {1'b0, phl};
        lo  <= pll;
        hi  <= phh;
        tin_r <= tzero ? 32'd0 : tword;
        p64 <= {hi, lo} + {mid, 16'd0};
        pt  <= p64 + {32'd0, tin_r};
        if (v[3] && pk == K_M) sr <= p64[31:0];             // m = t0 * N0 mod 2^32, the factor of the second pass
        if (v[4] && pk != K_M) cc <= s6[63:32];

        // bus registers, idle only
        if (we && !busy) begin
            case (addr)
                12'h300: n0[7:0]   <= wdata;
                12'h301: n0[15:8]  <= wdata;
                12'h302: n0[23:16] <= wdata;
                12'h303: n0[31:24] <= wdata;
                12'h304: dst_r <= wdata[3:0];
                12'h305: a_r   <= wdata[3:0];
                12'h306: b_r   <= wdata[3:0];
                12'h307: if (wdata[1:0] != 2'd3) begin
                    busy  <= 1'b1;
                    n     <= wdata[2] ? 4'd12 : 4'd8;
                    abase <= {a_r, 3'b000} + {1'b0, a_r, 2'b00};
                    bbase <= {b_r, 3'b000} + {1'b0, b_r, 2'b00};
                    dbase <= {dst_r, 3'b000} + {1'b0, dst_r, 2'b00};
                    i <= 4'd0;
                    if (wdata[1:0] == 2'd0) state <= S_LDB;
                    else start_alu(wdata[1:0] == 2'd1 ? J_ADD : J_SUB);
                end
                default: ;
            endcase
        end

        // sequencer
        case (state)
            S_LDB: begin
                sr <= rword; jj <= 4'd0; cc <= 32'd0; pk <= K_P1; state <= S_P1;
            end
            S_P1: begin
                if (jj == n + 4'd1) state <= S_P1D; else jj <= jj + 4'd1;
            end
            S_P1D: if (v == 5'd0) begin sr <= n0; pk <= K_M; jj <= 4'd0; state <= S_MM; end
            S_MM:  state <= S_MMD;
            S_MMD: if (v == 5'd0) begin pk <= K_P3; jj <= 4'd0; cc <= 32'd0; state <= S_P3; end
            S_P3: begin
                if (jj == n + 4'd1) state <= S_P3D; else jj <= jj + 4'd1;
            end
            S_P3D: if (v == 5'd0) begin
                if (i == n - 4'd1) start_alu(J_CMP);
                else begin i <= i + 4'd1; state <= S_LDB; end
            end
            S_ALU: begin
                if (!ph) begin
                    ra <= xs_ram ? ((aj == n) ? 32'd0 : rword) : tword;
                    ph <= 1'b1;
                end else begin
                    c <= ares[32];
                    ph <= 1'b0;
                    if (aj == alast) state <= S_ADN; else aj <= aj + 4'd1;
                end
            end
            S_ADN: begin
                case (job)
                    J_ADD:  start_alu(J_CMP);
                    J_SUB:  start_alu(c ? J_FADD : J_FCPY);
                    J_CMP:  start_alu(c ? J_FCPY : J_FSUB);
                    default: begin busy <= 1'b0; state <= S_IDLE; end
                endcase
            end
            default: ;
        endcase
    end

    // ---------------- bus read, registered like the other pages
    always @(posedge clk) begin
        rdata <= 8'h00;
        if (bus_ram) rdata <= rword[{addr[1:0], 3'b000} +: 8];
        else if (addr == 12'h308) rdata <= {7'd0, busy};
    end
endmodule
