import { BaseTonestack } from '../BaseTonestack';
import { Tapers, PotRole } from '~/utils/components';

export class Peavey5150 extends BaseTonestack {
  static definition() {
    return {
      id: 'p50',
      name: 'Pea50 Hi-Gain',
      schematic: 'Peavey5150',
      components: {
        RIN: 31e3,
        RL: 1e6,
        R1: 47e3,
        C1: 570e-12,
        C2: 22e-9,
        C3: 22e-9,
        RSH: 47e3,
        RB: 1e6,
        RM: 50e3,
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
      RIN, R1, RL, C1, C2, C3, RSH, RB, RM, RT1, RT2
    } = this.extractCoefficientVariables(controlValues);

  const t0 = 2.0e+23*RM;
  const t1 = RB*RM;
  const t2 = 5.358e+18*RT1;
  const t3 = RB*RT2;
  const t4 = RM*RT1;
  const t5 = RM*RT2;
  const t6 = 114000000000000.0*t4;
  const t7 = RM*t3;
  const t8 = RB*RT1;
  const t9 = RB*t4;
  const t10 = RT1*t3;
  const t11 = t3*t4;
  const denA = 2.0e+23*RB*RM + 9.4e+27*RB + 2.0e+23*RM*RT2 + 2.094e+29*RM + 9.4e+27*RT2 + 9.4e+33;
  const denB = 114000000000000.0*RB*RM*RT1 + 4400000000000000.0*RB*RM*RT2 + 5.410734e+21*RB*RM + 5.358e+18*RB*RT1 + 2.068e+20*RB*RT2 + 2.44584898e+26*RB + 114000000000000.0*RM*RT1*RT2 + 1.19358e+20*RM*RT1 + 1.217534e+21*RM*RT2 + 1.141318898e+27*RM + 5.358e+18*RT1*RT2 + 5.358e+24*RT1 + 3.7784898e+25*RT2 + 3.2426898e+31;
  const denC = 2508000.0*RB*RM*RT1*RT2 + 3017124000000.0*RB*RM*RT1 + 14685748000000.0*RB*RM*RT2 + 1.2897207268e+19*RB*RM + 117876000000.0*RB*RT1*RT2 + 1.36264656e+17*RB*RT1 + 4.76398956e+17*RB*RT2 + 3.69946790664e+23*RB + 627000000000.0*RM*RT1*RT2 + 6.45388656e+17*RM*RT1 + 6.41616624e+17*RM*RT2 + 1.8732146664e+22*RM + 18388656000000000.0*RT1*RT2 + 1.8388656e+22*RT1 + 1.8732146664e+22*RT2 + 3.43490664e+26;
  const denD = 6897.0*RB*RM*RT1*RT2 + 7099275216.0*RB*RM*RT1 + 7057782864.0*RB*RM*RT2 + 206053613304000.0*RB*RM + 202275216.0*RB*RT1*RT2 + 202275216000000.0*RB*RT1 + 206053613304000.0*RB*RT2 + 3.778397304e+18*RB;
  const numA = 0;
  const numB = 4.514e+21*RB*RM + 2.12158e+26*RB + 1.14e+20*RM*RT2 + 4.18958e+26*RM + 5.358e+24*RT2;
  const numC = 2508000000000.0*RB*RM*RT1 + 2508000000000.0*RB*RM*RT2 + 4.903228e+18*RB*RM + 1.17876e+17*RB*RT1 + 1.17876e+17*RB*RT2 + 1.1080344e+22*RB + 2.35752e+17*RM*RT1 + 4.71504e+17*RM*RT2 + 1.1080344e+22*RM + 1.1080344e+22*RT2;
  const numD = 2593272000.0*RB*RM*RT1 + 5186544000.0*RB*RM*RT2 + 121883784000000.0*RB*RM + 121883784000000.0*RB*RT2;

  return [
    [numA, numB, numC, numD],
    [denA, denB, denC, denD]
  ];
  }
}
