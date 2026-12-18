-- hdmi_top.vhd : HDMI 720p60, image produite par l'IP sprites (TP4 étape 3)
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity hdmi_top is
    port (
        clk_50       : in    std_logic;
        reset_n      : in    std_logic;
        pix_clk_o    : out   std_logic;
        pix_x_o      : out   std_logic_vector(10 downto 0);
        pix_y_o      : out   std_logic_vector(9 downto 0);
        pix_active_o : out   std_logic;
        new_frame_o  : out   std_logic;
        pix_rgb_i    : in    std_logic_vector(23 downto 0);
        hdmi_tx_clk  : out   std_logic;
        hdmi_tx_d    : out   std_logic_vector(23 downto 0);
        hdmi_tx_de   : out   std_logic;
        hdmi_tx_hs   : out   std_logic;
        hdmi_tx_vs   : out   std_logic;
        hdmi_tx_int  : in    std_logic;
        hdmi_i2c_scl : inout std_logic;
        hdmi_i2c_sda : inout std_logic
    );
end entity;

architecture rtl of hdmi_top is
    component pll_hdmi is
        port (refclk : in std_logic; rst : in std_logic;
              outclk_0 : out std_logic; locked : out std_logic);
    end component;
    signal pix_clk, pll_lock, pll_rst : std_logic;
    signal x : natural range 0 to 1279;
    signal y : natural range 0 to 719;
begin
    pll_rst <= not reset_n;
    pll : pll_hdmi port map (refclk => clk_50, rst => pll_rst,
                             outclk_0 => pix_clk, locked => pll_lock);
    cfg : entity work.adv7513_config
        port map (clk => clk_50, reset_n => reset_n, hdmi_tx_int => hdmi_tx_int,
                  ready => open, i2c_scl => hdmi_i2c_scl, i2c_sda => hdmi_i2c_sda);
    gen : entity work.hdmi_generator
        generic map (PIXEL_LATENCY => 2)
        port map (clk => pix_clk, reset_n => pll_lock,
                  o_x => x, o_y => y, o_active => pix_active_o, o_new_frame => new_frame_o,
                  o_hs => hdmi_tx_hs, o_vs => hdmi_tx_vs, o_de => hdmi_tx_de);
    pix_clk_o   <= pix_clk;
    pix_x_o     <= std_logic_vector(to_unsigned(x, 11));
    pix_y_o     <= std_logic_vector(to_unsigned(y, 10));
    hdmi_tx_d   <= pix_rgb_i;
    hdmi_tx_clk <= pix_clk;
end architecture;
