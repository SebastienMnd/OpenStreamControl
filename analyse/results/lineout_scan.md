# Scan rapide LINE-OUT (Stream 200 XLR)

| Test | Action | Son coupe sur LINE-OUT ? |
|---|---|---|
| Canal 15 | mute=1 + vol=0% | non |
| Canal 16 | mute=1 + vol=0% | non |
| Canal 17 | mute=1 + vol=0% | non |
| Canal 18 | mute=1 + vol=0% | non |
| Canal 19 | mute=1 + vol=0% | non |
| Canal 20 | mute=1 + vol=0% | non |
| Canal 21 | mute=1 + vol=0% | **OUI (COUPE)** |
| Canal 22 | mute=1 + vol=0% | non |
| RoutingMask=0x00 | mask=0x78 val=0x00 | non |
| RoutingMask=0x08 (Cre) | mask=0x78 val=0x08 | non |
| RoutingMask=0x10 (Aud) | mask=0x78 val=0x10 | non |
| RoutingMask=0x20 (Mic) | mask=0x78 val=0x20 | **OUI (COUPE)** |
| RoutingMask=0x40 (Lin) | mask=0x78 val=0x40 | **OUI (COUPE)** |
| Bit0=1 | mask=0x01 val=0x01 | non |
| Bit1=1 (BusToggle) | mask=0x02 val=0x02 | non |
| Bit2=1 | mask=0x04 val=0x04 | non |
| Bit7=1 (AuxLink) | mask=0x80 val=0x80 | non |
