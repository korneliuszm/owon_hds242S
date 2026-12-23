// Multi boot: holds rebootn low for 8 us (DS300 section 2.8.11 asks for 2.5 us) so the FPGA reloads itself from
// flash_addr << 16. High from configuration on, also before the clock runs. The address is set 16 clocks ahead of the
// fall, as nothing says when the chip takes it.
module fpga_reboot (
    input        clk,
    input        rst,
    input        request,
    input  [7:0] flash_addr
);
    reg       rebootn;
    reg [7:0] addr;
    reg [9:0] left;
    initial begin
        rebootn = 1'b1;
        addr = 8'h00;
        left = 10'd0;
    end
    always @(posedge clk) begin
        if (rst) begin
            rebootn <= 1'b1;
            left <= 10'd0;
        end else begin
            rebootn <= left == 10'd0 || left > 10'd1000;
            if (left != 10'd0) left <= left - 10'd1;
            else if (request) begin
                addr <= flash_addr;
                left <= 10'd1016;
            end
        end
    end
    (* dont_touch = "true", keep *)     // no outputs, so TD or Yosys would remove it
    EG_LOGIC_MBOOT #(.ADDR_SOURCE_SEL("DYNAMIC")) mboot (.rebootn(rebootn), .dynamic_addr(addr));
endmodule
