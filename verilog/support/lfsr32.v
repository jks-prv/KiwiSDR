/*
--------------------------------------------------------------------------------
This library is free software; you can redistribute it and/or
modify it under the terms of the GNU Library General Public
License as published by the Free Software Foundation; either
version 2 of the License, or (at your option) any later version.
This library is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
Library General Public License for more details.
You should have received a copy of the GNU Library General Public
License along with this library; if not, write to the
Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
Boston, MA  02110-1301, USA.
--------------------------------------------------------------------------------
*/

// Copyright (c) 2026 John Seamons, ZL4VO/KF6VO

`timescale 1ns / 100ps

module lfsr32
    (
        input  wire clk,
        input  wire rst,
        input  wire en,
        output reg  [31:0] d
	);
	
    wire feedback_taps = d[31] ^ d[30] ^ d[29] ^ d[9];

    always @(posedge clk) begin
        if (rst)
            d <= 32'hACE12345;      // non-zero seed
        else
        if (en)
            d <= {d[30:0], feedback_taps};
    end

endmodule
