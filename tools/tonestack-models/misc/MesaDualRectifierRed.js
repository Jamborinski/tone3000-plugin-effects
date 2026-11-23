import { BaseTonestack } from '../BaseTonestack';
import { Tapers, PotRole } from '~/utils/components';

export class MesaDualRectifierRed extends BaseTonestack {
  static definition() {
    return {
      id: 'rect',
      name: 'Rec Hi-Gain',
      schematic: 'MesaDualRectifierRed',
      components: {
        RIN: 1e3,
        RL: 1e6,
        R1: 47e3,
        C1: 680e-12,
        C2: 20e-9,
        C3: 20e-9,
        RPRE: 22e3,
        CPRE: 3e-9,
        RPRP: 12.5e3,
        RB: 1e6,
        RM: 25e3,
        RT: 250e3
      },
      controls: {
        RB: {
          taper: Tapers['10A'],
          role: PotRole.VR
        },
        RM: Tapers.Linear,
        RT: Tapers.Linear
      }
    };
  }

  calculateCoefficients(controlValues) {
    const {
      RIN, R1, RL, C1, C2, C3, RPRE, CPRE, RPRP, RB, RM, RT1, RT2
    } = this.extractCoefficientVariables(controlValues);

  const t0 = 2.5e+24*RB;
  const t1 = 8.5e+22*RT1;
  const t2 = RM*RT2;
  const t3 = RB*RM;
  const t4 = RB*RT1;
  const t5 = RB*RT2;
  const t6 = RM*RT1;
  const t7 = RT1*RT2;
  const t8 = RM*t4;
  const t9 = RB*t2;
  const t10 = RB*t7;
  const t11 = RT1*t2;
  const t12 = t2*t4;
  const denA = 1.25e+32*RB + 1.25e+32*RM + 1.25e+32*RT2 + 1.25e+38;
  const denB = 2.5e+24*RB*RM + 8.5e+22*RB*RT1 + 2.5e+24*RB*RT2 + 3.2130225e+30*RB + 8.5e+22*RM*RT1 + 5.0e+24*RM*RT2 + 5.7130225e+30*RM + 8.5e+22*RT1*RT2 + 8.5e+28*RT1 + 7.130225e+29*RT2 + 2.530225e+35;
  const denC = 1700000000000000.0*RB*RM*RT1 + 50000000000000000.0*RB*RM*RT2 + 6.186045e+22*RB*RM + 1700000000000000.0*RB*RT1*RT2 + 2.1269975e+21*RB*RT1 + 1.186045e+22*RB*RT2 + 3.5743110975e+27*RB + 3400000000000000.0*RM*RT1*RT2 + 3.8269975e+21*RM*RT1 + 1.89209e+22*RM*RT2 + 1.4313610975e+27*RM + 4.269975e+20*RT1*RT2 + 1.719975e+26*RT1 + 9.172610975e+26*RT2 + 2.50085975e+31;
  const denD = 34000000.0*RB*RM*RT1*RT2 + 40907950000000.0*RB*RM*RT1 + 189209000000000.0*RB*RM*RT2 + 1.440422395e+19*RB*RM + 6907950000000.0*RB*RT1*RT2 + 2.3144412e+18*RB*RT1 + 9.26322395e+18*RB*RT2 + 2.672091893e+23*RB + 10551900000000.0*RM*RT1*RT2 + 8.583912e+17*RM*RT1 + 3.624519e+17*RM*RT2 + 1.70352393e+22*RM + 5.064912e+17*RT1*RT2 + 1.68912e+22*RT1 + 1.73871393e+22*RT2 + 1.65393e+25;
  const denE = 105519.0*RB*RM*RT1*RT2 + 8583912000.0*RB*RM*RT1 + 3624519000.0*RB*RM*RT2 + 170352393000000.0*RB*RM + 5064912000.0*RB*RT1*RT2 + 168912000000000.0*RB*RT1 + 173871393000000.0*RB*RT2 + 1.65393e+17*RB;
  const numA = 0;
  const numB = 2.585e+30*RB + 5.085e+30*RM + 8.5e+28*RT2;
  const numC = 5.17e+22*RB*RM + 1.7e+21*RB*RT1 + 1.7e+21*RB*RT2 + 4.273475e+26*RB + 3.4e+21*RM*RT1 + 3.4e+21*RM*RT2 + 6.860975e+26*RM + 1.685975e+26*RT2;
  const numD = 34000000000000.0*RB*RM*RT1 + 34000000000000.0*RB*RM*RT2 + 6.94895e+18*RB*RM + 1.7595e+17*RB*RT1 + 1.77395e+18*RB*RT2 + 1.65393e+22*RB + 3.519e+17*RM*RT1 + 3.519e+17*RM*RT2 + 1.65393e+22*RM + 1.65393e+22*RT2;
  const numE = 3519000000.0*RB*RM*RT1 + 3519000000.0*RB*RM*RT2 + 165393000000000.0*RB*RM + 165393000000000.0*RB*RT2;

  return [
    [numA, numB, numC, numD, numE],
    [denA, denB, denC, denD, denE]
  ];
  }
}
