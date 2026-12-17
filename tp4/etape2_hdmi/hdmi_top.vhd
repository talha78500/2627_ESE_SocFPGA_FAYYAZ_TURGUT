-- hdmi_top.vhd : HDMI 720p60 + mire de test (TP4 étape 2)
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity hdmi_top is
    port (
        clk_50       : in    std_logic;
        reset_n      : in    std_logic;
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

    signal pix_clk, pll_lock, pll_rst, active : std_logic;
    signal x : natural range 0 to 1279;
    signal y : natural range 0 to 719;

begin

    pll_rst <= not reset_n;                 -- reset de la PLL actif à 1
    pll : pll_hdmi port map (refclk => clk_50, rst => pll_rst,
                             outclk_0 => pix_clk, locked => pll_lock);

    cfg : entity work.adv7513_config       -- config I2C de l'ADV7513 (50 MHz)
        port map (clk => clk_50, reset_n => reset_n, hdmi_tx_int => hdmi_tx_int,
                  ready => open, i2c_scl => hdmi_i2c_scl, i2c_sda => hdmi_i2c_sda);

    gen : entity work.hdmi_generator       -- timings 720p60, PIXEL_LATENCY = 1 par défaut
        port map (clk => pix_clk, reset_n => pll_lock,
                  o_x => x, o_y => y, o_active => active, o_new_frame => open,
                  o_hs => hdmi_tx_hs, o_vs => hdmi_tx_vs, o_de => hdmi_tx_de);

    -- Mire : R = x, G = y, B = 0x80, avec 1 cycle de latence
    process (pix_clk)
    begin
        if rising_edge(pix_clk) then
            if active = '1' then
                hdmi_tx_d <= std_logic_vector(to_unsigned(x mod 256, 8))
                           & std_logic_vector(to_unsigned(y mod 256, 8)) & x"80";
            else
                hdmi_tx_d <= (others => '0');
            end if;
        end if;
    end process;

    hdmi_tx_clk <= pix_clk;

end architecture;
