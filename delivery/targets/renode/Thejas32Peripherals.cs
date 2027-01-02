using System;
using System.Collections.Generic;
using Antmicro.Renode.Core;
using Antmicro.Renode.Core.Structure.Registers;
using Antmicro.Renode.Logging;
using Antmicro.Renode.Peripherals.Bus;
using Antmicro.Renode.Peripherals.Timers;
using Antmicro.Renode.Time;

namespace Antmicro.Renode.Peripherals.Timers
{
    public class Thejas32Timer : IDoubleWordPeripheral, IKnownSize
    {
        private const int ChannelCount = 3;
        private const ulong DefaultFrequency = 100000000;

        private readonly LimitTimer[] timers = new LimitTimer[ChannelCount];
        private readonly uint[] loadValues = new uint[ChannelCount];
        private readonly uint[] ctrlValues = new uint[ChannelCount];
        private readonly bool[] intStatus = new bool[ChannelCount];

        public GPIO IRQ0 { get; }
        public GPIO IRQ1 { get; }
        public GPIO IRQ2 { get; }

        public long Size => 0x100;

        public Thejas32Timer(IMachine machine)
        {
            IRQ0 = new GPIO();
            IRQ1 = new GPIO();
            IRQ2 = new GPIO();

            for (int i = 0; i < ChannelCount; i++)
            {
                int ch = i;
                timers[i] = new LimitTimer(machine.ClockSource, DefaultFrequency, this, $"timer{i}", limit: 0xFFFFFFFF, direction: Direction.Descending, enabled: false, workMode: WorkMode.Periodic, eventEnabled: true);
                timers[i].LimitReached += () => OnLimitReached(ch);
            }
        }

        private GPIO GetIrq(int ch)
        {
            switch (ch)
            {
                case 0: return IRQ0;
                case 1: return IRQ1;
                case 2: return IRQ2;
                default: return IRQ0;
            }
        }

        private void OnLimitReached(int ch)
        {
            if ((ctrlValues[ch] & 0x4u) != 0)
            {
                intStatus[ch] = true;
                GetIrq(ch).Set(true);
            }
        }

        public void Reset()
        {
            for (int i = 0; i < ChannelCount; i++)
            {
                timers[i].Reset();
                loadValues[i] = 0;
                ctrlValues[i] = 0;
                intStatus[i] = false;
                GetIrq(i).Set(false);
            }
        }

        public uint ReadDoubleWord(long offset)
        {
            int ch = (int)(offset / 0x14);
            long reg = offset % 0x14;
            if (ch < 0 || ch >= ChannelCount)
            {
                return 0;
            }

            switch (reg)
            {
                case 0x00: // LOAD
                    return loadValues[ch];
                case 0x04: // VALUE
                    return (uint)timers[ch].Value;
                case 0x08: // CTRL
                    return ctrlValues[ch];
                case 0x0C: // EOI (read clears interrupt)
                    intStatus[ch] = false;
                    GetIrq(ch).Set(false);
                    return 0;
                case 0x10: // STAT
                    return intStatus[ch] ? 1u : 0u;
                default:
                    return 0;
            }
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            int ch = (int)(offset / 0x14);
            long reg = offset % 0x14;
            if (ch < 0 || ch >= ChannelCount)
            {
                return;
            }

            switch (reg)
            {
                case 0x00: // LOAD
                    loadValues[ch] = value;
                    timers[ch].Limit = value == 0 ? 1u : value;
                    timers[ch].Value = timers[ch].Limit;
                    break;
                case 0x08: // CTRL: bit0=ENABLE, bit1=PERIODIC, bit2=INTR_EN
                    ctrlValues[ch] = value;
                    bool en = (value & 0x1u) != 0;
                    bool periodic = (value & 0x2u) != 0;
                    bool irqEn = (value & 0x4u) != 0;
                    timers[ch].Mode = periodic ? WorkMode.Periodic : WorkMode.OneShot;
                    timers[ch].EventEnabled = irqEn;
                    if (!irqEn)
                    {
                        intStatus[ch] = false;
                        GetIrq(ch).Set(false);
                    }
                    timers[ch].Enabled = en;
                    break;
                default:
                    break;
            }
        }
    }
}

namespace Antmicro.Renode.Peripherals.GPIOPort
{
    public class Thejas32Gpio : BaseGPIOPort, IDoubleWordPeripheral, IKnownSize
    {
        private uint dirReg;
        private uint dataReg;

        public long Size => 0x41000;

        public Thejas32Gpio(IMachine machine) : base(machine, 16)
        {
        }

        public override void Reset()
        {
            base.Reset();
            dirReg = 0;
            dataReg = 0;
        }

        public uint ReadDoubleWord(long offset)
        {
            if (offset == 0x40000)
            {
                return dirReg;
            }
            if (offset >= 0 && offset < 0x40000)
            {
                uint mask = (uint)(offset >> 2) & 0xFFFFu;
                return dataReg & mask;
            }
            return 0;
        }

        public void WriteDoubleWord(long offset, uint value)
        {
            if (offset == 0x40000)
            {
                dirReg = value & 0xFFFFu;
                return;
            }
            if (offset >= 0 && offset < 0x40000)
            {
                uint mask = (uint)(offset >> 2) & 0xFFFFu;
                dataReg = (dataReg & ~mask) | (value & mask);
                for (int i = 0; i < 16; i++)
                {
                    if ((mask & (1u << i)) != 0 && (dirReg & (1u << i)) != 0)
                    {
                        Connections[i].Set((dataReg & (1u << i)) != 0);
                    }
                }
            }
        }
    }
}
